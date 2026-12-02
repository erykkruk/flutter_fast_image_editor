// Host-side regression tests for the native layer. The Dart tests cannot load
// the FFI library on the CI host, so these call src/image_edit.cpp directly.
//
// Build and run from the package root (same flags as CI):
//   g++ -std=c++11 -g -w -fsanitize=address,undefined -fno-sanitize=shift \
//     -fno-sanitize-recover=all -Isrc \
//     test/native/image_edit_native_test.cpp src/image_edit.cpp -o native_test
//   ./native_test

// image_edit.cpp keeps stb internal, so the test compiles its own copy.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STB_IMAGE_WRITE_STATIC

#include "image_edit.h"
#include "stb_image.h"
#include "stb_image_write.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

static const int BLUR_PASSES = 3;
static const int CHANNELS = 3;
static const int JPEG_QUALITY = 90;
static const int EXIF_ORIENTATION_ROTATE_90 = 6;
static const uint32_t HUGE_IFD_OFFSET = 0xFFFFFFF0u;

static int failures = 0;

#define EXPECT(cond, msg)                                         \
    do {                                                          \
        if (!(cond)) {                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, \
                    msg);                                         \
            failures++;                                           \
        }                                                         \
    } while (0)

static void append_bytes(void* context, void* data, int size) {
    std::vector<uint8_t>* out = (std::vector<uint8_t>*)context;
    const uint8_t* bytes = (const uint8_t*)data;
    out->insert(out->end(), bytes, bytes + size);
}

static std::vector<uint8_t> make_pixels(int w, int h) {
    std::vector<uint8_t> pixels(w * h * CHANNELS);
    unsigned int seed = 12345u;
    for (size_t i = 0; i < pixels.size(); i++) {
        seed = seed * 1103515245u + 12345u;
        pixels[i] = (uint8_t)(seed >> 16);
    }
    return pixels;
}

static std::vector<uint8_t> encode_png(const std::vector<uint8_t>& pixels,
                                       int w, int h) {
    std::vector<uint8_t> out;
    stbi_write_png_to_func(append_bytes, &out, w, h, CHANNELS, pixels.data(),
                           w * CHANNELS);
    return out;
}

static std::vector<uint8_t> encode_jpeg(const std::vector<uint8_t>& pixels,
                                        int w, int h) {
    std::vector<uint8_t> out;
    stbi_write_jpg_to_func(append_bytes, &out, w, h, CHANNELS, pixels.data(),
                           JPEG_QUALITY);
    return out;
}

// Inserts a big-endian APP1/Exif segment right after SOI. The IFD holds one
// Orientation entry, and ifd_offset is written as given so tests can point it
// anywhere.
static std::vector<uint8_t> with_exif(const std::vector<uint8_t>& jpeg,
                                      uint32_t ifd_offset,
                                      uint16_t orientation) {
    std::vector<uint8_t> tiff = {
        'M', 'M', 0x00, 0x2A,
        (uint8_t)(ifd_offset >> 24), (uint8_t)(ifd_offset >> 16),
        (uint8_t)(ifd_offset >> 8), (uint8_t)ifd_offset,
        0x00, 0x01,                                      // 1 entry
        0x01, 0x12, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01,  // Orientation, SHORT
        (uint8_t)(orientation >> 8), (uint8_t)orientation, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,                          // next IFD
    };
    std::vector<uint8_t> payload = {'E', 'x', 'i', 'f', 0x00, 0x00};
    payload.insert(payload.end(), tiff.begin(), tiff.end());
    int segment_length = (int)payload.size() + 2;

    std::vector<uint8_t> out(jpeg.begin(), jpeg.begin() + 2);
    out.push_back(0xFF);
    out.push_back(0xE1);
    out.push_back((uint8_t)(segment_length >> 8));
    out.push_back((uint8_t)segment_length);
    out.insert(out.end(), payload.begin(), payload.end());
    out.insert(out.end(), jpeg.begin() + 2, jpeg.end());
    return out;
}

static int clamp_index(int i, int n) {
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}

// Straightforward re-summing box blur: the definition the optimized sliding
// window in image_edit.cpp must match exactly.
static void reference_blur(std::vector<uint8_t>& pixels, int w, int h,
                           int radius) {
    std::vector<uint8_t> tmp(pixels.size());
    int count = 2 * radius + 1;
    for (int pass = 0; pass < BLUR_PASSES; pass++) {
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                for (int c = 0; c < CHANNELS; c++) {
                    int sum = 0;
                    for (int k = -radius; k <= radius; k++) {
                        sum += pixels[(y * w + clamp_index(x + k, w)) *
                                      CHANNELS + c];
                    }
                    tmp[(y * w + x) * CHANNELS + c] = (uint8_t)(sum / count);
                }
            }
        }
        for (int x = 0; x < w; x++) {
            for (int y = 0; y < h; y++) {
                for (int c = 0; c < CHANNELS; c++) {
                    int sum = 0;
                    for (int k = -radius; k <= radius; k++) {
                        sum += tmp[(clamp_index(y + k, h) * w + x) *
                                   CHANNELS + c];
                    }
                    pixels[(y * w + x) * CHANNELS + c] =
                        (uint8_t)(sum / count);
                }
            }
        }
    }
}

static std::vector<uint8_t> decode(const uint8_t* data, int size, int* w,
                                   int* h) {
    int channels = 0;
    uint8_t* pixels =
        stbi_load_from_memory(data, size, w, h, &channels, CHANNELS);
    std::vector<uint8_t> out;
    if (pixels != NULL) {
        out.assign(pixels, pixels + (*w) * (*h) * CHANNELS);
        stbi_image_free(pixels);
    }
    return out;
}

static std::vector<uint8_t> run_blur(const std::vector<uint8_t>& png,
                                     int radius, float region_top, int* w,
                                     int* h) {
    uint8_t* output = NULL;
    int output_size = 0;
    int result = image_edit_blur(png.data(), (int)png.size(), radius,
                                 region_top, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                 0.0f, &output, &output_size, JPEG_QUALITY);
    EXPECT(result == EDIT_SUCCESS, "blur returns success");
    std::vector<uint8_t> pixels;
    if (result == EDIT_SUCCESS) {
        pixels = decode(output, output_size, w, h);
        image_edit_free_buffer(output);
    }
    return pixels;
}

static void test_blur_matches_reference(int w, int h, int radius) {
    // Arrange
    std::vector<uint8_t> original = make_pixels(w, h);
    std::vector<uint8_t> expected = original;
    reference_blur(expected, w, h, radius);

    // Act
    int out_w = 0, out_h = 0;
    std::vector<uint8_t> actual =
        run_blur(encode_png(original, w, h), radius, 0.0f, &out_w, &out_h);

    // Assert
    EXPECT(out_w == w && out_h == h, "blur keeps dimensions");
    EXPECT(actual == expected, "blur matches the re-summing reference");
}

static void test_blur_region_leaves_rest_untouched() {
    // Arrange
    const int w = 20, h = 20, radius = 30;
    std::vector<uint8_t> original = make_pixels(w, h);

    // Act
    int out_w = 0, out_h = 0;
    std::vector<uint8_t> actual =
        run_blur(encode_png(original, w, h), radius, 0.5f, &out_w, &out_h);

    // Assert
    size_t half = (size_t)(h / 2) * w * CHANNELS;
    EXPECT(actual.size() == original.size(), "region blur keeps size");
    EXPECT(actual.size() == original.size() &&
               memcmp(actual.data() + half, original.data() + half,
                      original.size() - half) == 0,
           "pixels outside the region are unchanged");
}

static int run_grayscale(const std::vector<uint8_t>& jpeg, int* w, int* h) {
    uint8_t* output = NULL;
    int output_size = 0;
    int result = image_edit_grayscale(jpeg.data(), (int)jpeg.size(), 0.0f,
                                      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                      &output, &output_size, JPEG_QUALITY);
    if (result == EDIT_SUCCESS) {
        decode(output, output_size, w, h);
        image_edit_free_buffer(output);
    }
    return result;
}

static void test_exif_huge_ifd_offset_is_ignored() {
    // Arrange: before the fix this offset wrapped ifd_start negative and the
    // parser read before the input buffer (ASan reports it).
    const int w = 16, h = 8;
    std::vector<uint8_t> jpeg = with_exif(
        encode_jpeg(make_pixels(w, h), w, h), HUGE_IFD_OFFSET,
        EXIF_ORIENTATION_ROTATE_90);

    // Act
    int out_w = 0, out_h = 0;
    int result = run_grayscale(jpeg, &out_w, &out_h);

    // Assert
    EXPECT(result == EDIT_SUCCESS, "malformed EXIF still decodes");
    EXPECT(out_w == w && out_h == h, "malformed EXIF is treated as upright");
}

static void test_exif_valid_orientation_still_applies() {
    // Arrange: IFD right after the 8-byte TIFF header.
    const int w = 16, h = 8;
    std::vector<uint8_t> jpeg = with_exif(
        encode_jpeg(make_pixels(w, h), w, h), 8, EXIF_ORIENTATION_ROTATE_90);

    // Act
    int out_w = 0, out_h = 0;
    int result = run_grayscale(jpeg, &out_w, &out_h);

    // Assert
    EXPECT(result == EDIT_SUCCESS, "valid EXIF decodes");
    EXPECT(out_w == h && out_h == w, "orientation 6 swaps width and height");
}

// One filter of a chain, laid out as one row of image_edit_apply_chain params.
struct ChainOp {
    int32_t type;
    float value;
    float sharpen_radius;
    float region_top;
    float radial_radius;
};

static int run_chain(const std::vector<ChainOp>& ops,
                     const std::vector<uint8_t>& input,
                     std::vector<uint8_t>* output) {
    std::vector<int32_t> types;
    std::vector<float> params;
    for (size_t i = 0; i < ops.size(); i++) {
        types.push_back(ops[i].type);
        std::vector<float> row(EDIT_CHAIN_PARAM_COUNT, 0.0f);
        row[EDIT_CHAIN_PARAM_VALUE] = ops[i].value;
        row[EDIT_CHAIN_PARAM_SHARPEN_RADIUS] = ops[i].sharpen_radius;
        row[EDIT_CHAIN_PARAM_REGION_TOP] = ops[i].region_top;
        row[EDIT_CHAIN_PARAM_RADIAL_RADIUS] = ops[i].radial_radius;
        params.insert(params.end(), row.begin(), row.end());
    }
    uint8_t* out = NULL;
    int out_size = 0;
    int result = image_edit_apply_chain(
        input.data(), (int)input.size(), types.data(), params.data(),
        (int)ops.size(), &out, &out_size, JPEG_QUALITY);
    if (result == EDIT_SUCCESS) {
        output->assign(out, out + out_size);
        image_edit_free_buffer(out);
    }
    return result;
}

// Runs one chain op through its single-filter function.
static int run_single(const ChainOp& op, const std::vector<uint8_t>& input,
                      std::vector<uint8_t>* output) {
    uint8_t* out = NULL;
    int out_size = 0;
    const uint8_t* in = input.data();
    int n = (int)input.size();
    float top = op.region_top, rr = op.radial_radius;
    int result = EDIT_ERROR_INVALID_PARAM;
    switch (op.type) {
        case EDIT_OP_BLUR:
            result = image_edit_blur(in, n, (int)op.value, top, 0, 0, 0, 0, 0,
                                     rr, &out, &out_size, JPEG_QUALITY);
            break;
        case EDIT_OP_SEPIA:
            result = image_edit_sepia(in, n, op.value, top, 0, 0, 0, 0, 0, rr,
                                      &out, &out_size, JPEG_QUALITY);
            break;
        case EDIT_OP_SATURATION:
            result = image_edit_saturation(in, n, op.value, top, 0, 0, 0, 0,
                                           0, rr, &out, &out_size,
                                           JPEG_QUALITY);
            break;
        case EDIT_OP_BRIGHTNESS:
            result = image_edit_brightness(in, n, op.value, top, 0, 0, 0, 0,
                                           0, rr, &out, &out_size,
                                           JPEG_QUALITY);
            break;
        case EDIT_OP_CONTRAST:
            result = image_edit_contrast(in, n, op.value, top, 0, 0, 0, 0, 0,
                                         rr, &out, &out_size, JPEG_QUALITY);
            break;
        case EDIT_OP_SHARPEN:
            result = image_edit_sharpen(in, n, op.value,
                                        (int)op.sharpen_radius, top, 0, 0, 0,
                                        0, 0, rr, &out, &out_size,
                                        JPEG_QUALITY);
            break;
        case EDIT_OP_GRAYSCALE:
            result = image_edit_grayscale(in, n, top, 0, 0, 0, 0, 0, rr, &out,
                                          &out_size, JPEG_QUALITY);
            break;
    }
    if (result == EDIT_SUCCESS) {
        output->assign(out, out + out_size);
        image_edit_free_buffer(out);
    }
    return result;
}

static std::vector<ChainOp> every_filter() {
    std::vector<ChainOp> ops;
    ops.push_back(ChainOp{EDIT_OP_SEPIA, 0.6f, 0, 0.0f, 0.0f});
    ops.push_back(ChainOp{EDIT_OP_CONTRAST, 1.3f, 0, 0.25f, 0.0f});
    ops.push_back(ChainOp{EDIT_OP_BLUR, 3, 0, 0.0f, 0.4f});
    ops.push_back(ChainOp{EDIT_OP_SHARPEN, 0.8f, 2, 0.0f, 0.0f});
    ops.push_back(ChainOp{EDIT_OP_SATURATION, 1.5f, 0, 0.5f, 0.0f});
    ops.push_back(ChainOp{EDIT_OP_BRIGHTNESS, 0.1f, 0, 0.0f, 0.0f});
    ops.push_back(ChainOp{EDIT_OP_GRAYSCALE, 0, 0, 0.0f, 0.3f});
    return ops;
}

static void test_chain_matches_filters_one_by_one_on_png() {
    // Arrange: PNG is lossless, so skipping the re-encodes must not change a
    // single byte.
    const int w = 23, h = 19;
    std::vector<uint8_t> png = encode_png(make_pixels(w, h), w, h);
    std::vector<ChainOp> ops = every_filter();
    std::vector<uint8_t> expected = png;
    for (size_t i = 0; i < ops.size(); i++) {
        std::vector<uint8_t> next;
        EXPECT(run_single(ops[i], expected, &next) == EDIT_SUCCESS,
               "single filter succeeds");
        expected.swap(next);
    }

    // Act
    std::vector<uint8_t> actual;
    int result = run_chain(ops, png, &actual);

    // Assert
    EXPECT(result == EDIT_SUCCESS, "chain succeeds");
    EXPECT(actual == expected, "chain equals the filters applied one by one");
}

static void test_chain_of_one_equals_the_filter() {
    // Arrange: a JPEG, so the single encode is the same lossy step.
    const int w = 21, h = 13;
    std::vector<uint8_t> jpeg = encode_jpeg(make_pixels(w, h), w, h);
    std::vector<ChainOp> ops = every_filter();

    for (size_t i = 0; i < ops.size(); i++) {
        // Act
        std::vector<uint8_t> single, chained;
        int single_result = run_single(ops[i], jpeg, &single);
        int chain_result =
            run_chain(std::vector<ChainOp>(1, ops[i]), jpeg, &chained);

        // Assert
        EXPECT(single_result == EDIT_SUCCESS && chain_result == EDIT_SUCCESS,
               "both succeed");
        EXPECT(single == chained, "chain of one equals the single filter");
    }
}

static void test_chain_keeps_exif_orientation() {
    // Arrange
    const int w = 16, h = 8;
    std::vector<uint8_t> jpeg = with_exif(
        encode_jpeg(make_pixels(w, h), w, h), 8, EXIF_ORIENTATION_ROTATE_90);

    // Act
    std::vector<uint8_t> output;
    int result = run_chain(every_filter(), jpeg, &output);

    // Assert
    int out_w = 0, out_h = 0;
    decode(output.data(), (int)output.size(), &out_w, &out_h);
    EXPECT(result == EDIT_SUCCESS, "chain on EXIF JPEG succeeds");
    EXPECT(out_w == h && out_h == w, "chain applies orientation once");
}

static void test_chain_reports_the_same_errors() {
    // Arrange
    const int w = 8, h = 8;
    std::vector<uint8_t> png = encode_png(make_pixels(w, h), w, h);
    std::vector<uint8_t> corrupt(png.begin(), png.begin() + 12);
    ChainOp bad_blur = {EDIT_OP_BLUR, 0, 0, 0.0f, 0.0f};
    ChainOp sepia = {EDIT_OP_SEPIA, 1.0f, 0, 0.0f, 0.0f};
    ChainOp unknown = {99, 0, 0, 0.0f, 0.0f};
    std::vector<uint8_t> out;

    // Act + Assert: the first filter checks its parameters before decoding,
    // later ones only after, exactly like running them one by one.
    std::vector<ChainOp> blur_first;
    blur_first.push_back(bad_blur);
    blur_first.push_back(sepia);
    EXPECT(run_chain(blur_first, corrupt, &out) == EDIT_ERROR_INVALID_PARAM,
           "invalid first filter wins over corrupt input");

    std::vector<ChainOp> blur_second;
    blur_second.push_back(sepia);
    blur_second.push_back(bad_blur);
    EXPECT(run_chain(blur_second, corrupt, &out) == EDIT_ERROR_DECODE_FAILED,
           "corrupt input wins over an invalid later filter");
    EXPECT(run_chain(blur_second, png, &out) == EDIT_ERROR_INVALID_PARAM,
           "invalid later filter fails the chain");
    EXPECT(run_chain(std::vector<ChainOp>(1, unknown), png, &out) ==
               EDIT_ERROR_INVALID_PARAM,
           "unknown op type is rejected");
    EXPECT(run_chain(std::vector<ChainOp>(EDIT_CHAIN_MAX_OPS + 1, sepia), png,
                     &out) == EDIT_ERROR_INVALID_PARAM,
           "too long chain is rejected");

    int32_t type = EDIT_OP_SEPIA;
    uint8_t* raw = NULL;
    int raw_size = 0;
    EXPECT(image_edit_apply_chain(png.data(), (int)png.size(), &type, NULL, 1,
                                  &raw, &raw_size, JPEG_QUALITY) ==
               EDIT_ERROR_NULL_INPUT,
           "null params are rejected");
    float params[EDIT_CHAIN_PARAM_COUNT] = {0};
    EXPECT(image_edit_apply_chain(png.data(), (int)png.size(), &type, params,
                                  0, &raw, &raw_size, JPEG_QUALITY) ==
               EDIT_ERROR_INVALID_PARAM,
           "empty chain is rejected");
}

int main() {
    test_blur_matches_reference(17, 11, 1);
    test_blur_matches_reference(17, 11, 4);
    test_blur_matches_reference(17, 11, 50);
    test_blur_region_leaves_rest_untouched();
    test_exif_huge_ifd_offset_is_ignored();
    test_exif_valid_orientation_still_applies();
    test_chain_matches_filters_one_by_one_on_png();
    test_chain_of_one_equals_the_filter();
    test_chain_keeps_exif_orientation();
    test_chain_reports_the_same_errors();

    if (failures > 0) {
        fprintf(stderr, "%d native check(s) failed\n", failures);
        return 1;
    }
    printf("All native checks passed\n");
    return 0;
}
