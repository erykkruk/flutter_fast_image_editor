#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
// flutter_bicubic_resize, a dependency of this package, compiles its own copy
// of stb. Keep ours internal so static linking on iOS sees no duplicates.
#define STB_IMAGE_STATIC
#define STB_IMAGE_WRITE_STATIC

#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM

#include "stb_image.h"
#include "stb_image_write.h"
#include "image_edit.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

// ============================================================================
// WriteContext for stbi_write to memory
// ============================================================================

typedef struct {
    uint8_t* data;
    int size;
    int capacity;
    int failed;
} WriteContext;

static void write_func(void* context, void* data, int size) {
    WriteContext* ctx = (WriteContext*)context;
    if (ctx->failed) return;
    int new_capacity = ctx->capacity;
    while (ctx->size + size > new_capacity) {
        new_capacity *= 2;
    }
    if (new_capacity != ctx->capacity) {
        uint8_t* grown = (uint8_t*)realloc(ctx->data, new_capacity);
        if (grown == NULL) {
            ctx->failed = 1;
            return;
        }
        ctx->data = grown;
        ctx->capacity = new_capacity;
    }
    memcpy(ctx->data + ctx->size, data, size);
    ctx->size += size;
}

// ============================================================================
// Helper: clamp int to 0-255
// ============================================================================

static inline int clamp255(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return v;
}

static inline float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// ============================================================================
// Helper: check if pixel is in region
// ============================================================================

static inline int in_region(int x, int y, int w, int h,
                            float region_top, float region_bottom,
                            float region_left, float region_right,
                            float radial_cx, float radial_cy,
                            float radial_radius) {
    // Radial mode: check if pixel is within circle
    if (radial_radius > 0.0f) {
        float min_dim = (float)(w < h ? w : h);
        float r_px = radial_radius * min_dim;

        // Convert Alignment coords (-1..1) to pixel coords
        float cx_px = (radial_cx + 1.0f) * 0.5f * (float)w;
        float cy_px = (radial_cy + 1.0f) * 0.5f * (float)h;

        float dx = (float)x - cx_px;
        float dy = (float)y - cy_px;
        return (dx * dx + dy * dy) <= (r_px * r_px);
    }

    // Rect mode: all zeros = full image
    if (region_top == 0.0f && region_bottom == 0.0f &&
        region_left == 0.0f && region_right == 0.0f) {
        return 1;
    }

    int top_limit = (int)(h * region_top);
    int bottom_start = h - (int)(h * region_bottom);
    int left_limit = (int)(w * region_left);
    int right_start = w - (int)(w * region_right);

    int in_top = (region_top > 0.0f && y < top_limit);
    int in_bottom = (region_bottom > 0.0f && y >= bottom_start);
    int in_left = (region_left > 0.0f && x < left_limit);
    int in_right = (region_right > 0.0f && x >= right_start);

    return in_top || in_bottom || in_left || in_right;
}

// ============================================================================
// EXIF Orientation parsing (JPEG only)
// ============================================================================

static int is_jpeg(const uint8_t* data, int size) {
    if (size < 3) return 0;
    return (data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF);
}

static int parse_exif_orientation(const uint8_t* data, int size) {
    if (size < 12) return 1;
    if (data[0] != 0xFF || data[1] != 0xD8) return 1;

    int offset = 2;
    while (offset + 4 < size) {
        if (data[offset] != 0xFF) return 1;
        uint8_t marker = data[offset + 1];
        if (marker == 0xFF) { offset++; continue; }

        if (marker == 0xE1) {
            int segment_length = (data[offset + 2] << 8) | data[offset + 3];
            int segment_start = offset + 4;
            if (segment_start + 6 > size) return 1;
            if (data[segment_start] != 'E' || data[segment_start + 1] != 'x' ||
                data[segment_start + 2] != 'i' || data[segment_start + 3] != 'f' ||
                data[segment_start + 4] != 0 || data[segment_start + 5] != 0)
                return 1;

            int tiff_start = segment_start + 6;
            if (tiff_start + 8 > size) return 1;
            int little_endian = (data[tiff_start] == 'I' && data[tiff_start + 1] == 'I');
            int big_endian = (data[tiff_start] == 'M' && data[tiff_start + 1] == 'M');
            if (!little_endian && !big_endian) return 1;

            uint32_t ifd_offset;
            if (little_endian) {
                ifd_offset = data[tiff_start + 4] | (data[tiff_start + 5] << 8) |
                            (data[tiff_start + 6] << 16) | (data[tiff_start + 7] << 24);
            } else {
                ifd_offset = (data[tiff_start + 4] << 24) | (data[tiff_start + 5] << 16) |
                            (data[tiff_start + 6] << 8) | data[tiff_start + 7];
            }

            // ifd_offset comes straight from the file: compare it unsigned
            // before adding, or a huge value wraps ifd_start negative and
            // the reads below land before the buffer.
            if (ifd_offset > (uint32_t)(size - tiff_start - 2)) return 1;
            int ifd_start = tiff_start + (int)ifd_offset;
            uint16_t num_entries;
            if (little_endian) {
                num_entries = data[ifd_start] | (data[ifd_start + 1] << 8);
            } else {
                num_entries = (data[ifd_start] << 8) | data[ifd_start + 1];
            }

            int entry_start = ifd_start + 2;
            for (int i = 0; i < num_entries; i++) {
                int entry_offset = entry_start + i * 12;
                if (entry_offset + 12 > size) return 1;
                uint16_t tag;
                if (little_endian) {
                    tag = data[entry_offset] | (data[entry_offset + 1] << 8);
                } else {
                    tag = (data[entry_offset] << 8) | data[entry_offset + 1];
                }
                if (tag == 0x0112) {
                    uint16_t orientation;
                    if (little_endian) {
                        orientation = data[entry_offset + 8] | (data[entry_offset + 9] << 8);
                    } else {
                        orientation = (data[entry_offset + 8] << 8) | data[entry_offset + 9];
                    }
                    return (orientation >= 1 && orientation <= 8) ? orientation : 1;
                }
            }
            return 1;
        }
        if (marker == 0xDA) return 1;
        int segment_length = (data[offset + 2] << 8) | data[offset + 3];
        offset += 2 + segment_length;
    }
    return 1;
}

static uint8_t* apply_orientation(uint8_t* pixels, int* width, int* height,
                                   int channels, int orientation) {
    if (orientation == 1) return pixels;
    int w = *width, h = *height;
    int new_w = w, new_h = h;
    if (orientation >= 5) { new_w = h; new_h = w; }

    uint8_t* result = (uint8_t*)malloc(new_w * new_h * channels);
    if (!result) return pixels;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int src_idx = (y * w + x) * channels;
            int dst_x, dst_y;
            switch (orientation) {
                case 2: dst_x = w - 1 - x; dst_y = y; break;
                case 3: dst_x = w - 1 - x; dst_y = h - 1 - y; break;
                case 4: dst_x = x; dst_y = h - 1 - y; break;
                case 5: dst_x = y; dst_y = x; break;
                case 6: dst_x = h - 1 - y; dst_y = x; break;
                case 7: dst_x = h - 1 - y; dst_y = w - 1 - x; break;
                case 8: dst_x = y; dst_y = w - 1 - x; break;
                default: dst_x = x; dst_y = y; break;
            }
            int dst_idx = (dst_y * new_w + dst_x) * channels;
            for (int c = 0; c < channels; c++) {
                result[dst_idx + c] = pixels[src_idx + c];
            }
        }
    }
    free(pixels);
    *width = new_w;
    *height = new_h;
    return result;
}

// ============================================================================
// Helper: decode image with EXIF orientation correction
// ============================================================================

static uint8_t* decode_image(const uint8_t* input_data, int input_size,
                              int* w, int* h, int* channels) {
    int jpeg = is_jpeg(input_data, input_size);
    int orientation = 1;
    if (jpeg) {
        orientation = parse_exif_orientation(input_data, input_size);
    }

    uint8_t* pixels = stbi_load_from_memory(
        input_data, input_size, w, h, channels, 0);
    if (pixels == NULL) return NULL;

    if (*channels != 3 && *channels != 4) {
        stbi_image_free(pixels);
        pixels = stbi_load_from_memory(
            input_data, input_size, w, h, channels, 3);
        if (pixels == NULL) return NULL;
        *channels = 3;
    }

    if (jpeg && orientation != 1) {
        pixels = apply_orientation(pixels, w, h, *channels, orientation);
    }

    return pixels;
}

// ============================================================================
// Helper: detect format and encode output
// ============================================================================

static int is_png(const uint8_t* data, int size) {
    if (size < 4) return 0;
    return (data[0] == 0x89 && data[1] == 0x50 &&
            data[2] == 0x4E && data[3] == 0x47);
}

static int encode_output(uint8_t* pixels, int w, int h, int channels,
                         int is_png_format, int quality,
                         uint8_t** output_data, int* output_size) {
    WriteContext ctx;
    ctx.capacity = w * h * channels;
    ctx.size = 0;
    ctx.failed = 0;
    ctx.data = (uint8_t*)malloc(ctx.capacity);
    if (ctx.data == NULL) return EDIT_ERROR_ALLOC_FAILED;

    int result;
    if (is_png_format) {
        result = stbi_write_png_to_func(
            write_func, &ctx, w, h, channels, pixels, w * channels);
    } else {
        if (quality < 1) quality = 1;
        if (quality > 100) quality = 100;
        result = stbi_write_jpg_to_func(
            write_func, &ctx, w, h, channels, pixels, quality);
    }

    if (ctx.failed) {
        free(ctx.data);
        return EDIT_ERROR_ALLOC_FAILED;
    }
    if (result == 0) {
        free(ctx.data);
        return EDIT_ERROR_ENCODE_FAILED;
    }

    // A failed shrink leaves the original block valid, so keep it.
    uint8_t* shrunk = (uint8_t*)realloc(ctx.data, ctx.size);
    *output_data = shrunk != NULL ? shrunk : ctx.data;
    *output_size = ctx.size;
    return EDIT_SUCCESS;
}

// ============================================================================
// Box blur implementation (single pass, horizontal + vertical)
// ============================================================================

static void box_blur_horizontal(uint8_t* src, uint8_t* dst, int w, int h,
                                int channels, int radius,
                                float region_top, float region_bottom,
                                float region_left, float region_right,
                                float radial_cx, float radial_cy,
                                float radial_radius) {
    for (int y = 0; y < h; y++) {
        // Running sum accumulators
        int sum[4] = {0, 0, 0, 0};
        int count = 0;

        // Initialize window for first pixel
        for (int kx = -radius; kx <= radius; kx++) {
            int sx = kx < 0 ? 0 : (kx >= w ? w - 1 : kx);
            int idx = (y * w + sx) * channels;
            for (int c = 0; c < channels; c++) {
                sum[c] += src[idx + c];
            }
            count++;
        }

        for (int x = 0; x < w; x++) {
            int dst_idx = (y * w + x) * channels;

            if (in_region(x, y, w, h, region_top, region_bottom,
                          region_left, region_right,
                          radial_cx, radial_cy, radial_radius)) {
                for (int c = 0; c < channels; c++) {
                    dst[dst_idx + c] = (uint8_t)(sum[c] / count);
                }
            } else {
                int src_idx = (y * w + x) * channels;
                for (int c = 0; c < channels; c++) {
                    dst[dst_idx + c] = src[src_idx + c];
                }
            }

            // Slide window: remove left pixel, add right pixel. Clamping
            // both ends keeps edge windows identical to a full re-sum while
            // staying O(1), so a large radius no longer costs O(radius)
            // for every pixel near the edges.
            int remove_x = x - radius;
            int add_x = x + radius + 1;
            if (remove_x < 0) remove_x = 0;
            if (add_x >= w) add_x = w - 1;
            int rem_idx = (y * w + remove_x) * channels;
            int add_idx = (y * w + add_x) * channels;
            for (int c = 0; c < channels; c++) {
                sum[c] += src[add_idx + c] - src[rem_idx + c];
            }
        }
    }
}

static void box_blur_vertical(uint8_t* src, uint8_t* dst, int w, int h,
                               int channels, int radius,
                               float region_top, float region_bottom,
                               float region_left, float region_right,
                               float radial_cx, float radial_cy,
                               float radial_radius) {
    for (int x = 0; x < w; x++) {
        int sum[4] = {0, 0, 0, 0};
        int count = 0;

        for (int ky = -radius; ky <= radius; ky++) {
            int sy = ky < 0 ? 0 : (ky >= h ? h - 1 : ky);
            int idx = (sy * w + x) * channels;
            for (int c = 0; c < channels; c++) {
                sum[c] += src[idx + c];
            }
            count++;
        }

        for (int y = 0; y < h; y++) {
            int dst_idx = (y * w + x) * channels;

            if (in_region(x, y, w, h, region_top, region_bottom,
                          region_left, region_right,
                          radial_cx, radial_cy, radial_radius)) {
                for (int c = 0; c < channels; c++) {
                    dst[dst_idx + c] = (uint8_t)(sum[c] / count);
                }
            } else {
                int src_idx = (y * w + x) * channels;
                for (int c = 0; c < channels; c++) {
                    dst[dst_idx + c] = src[src_idx + c];
                }
            }

            int remove_y = y - radius;
            int add_y = y + radius + 1;
            if (remove_y < 0) remove_y = 0;
            if (add_y >= h) add_y = h - 1;
            int rem_idx = (remove_y * w + x) * channels;
            int add_idx = (add_y * w + x) * channels;
            for (int c = 0; c < channels; c++) {
                sum[c] += src[add_idx + c] - src[rem_idx + c];
            }
        }
    }
}

// ============================================================================
// Pixel filters
//
// Each filter works in place on decoded pixels, so the exported single-filter
// functions and image_edit_apply_chain share the exact same pixel code.
// ============================================================================

#define REGION_PARAMS                                                  \
    float region_top, float region_bottom, float region_left,          \
    float region_right, float radial_cx, float radial_cy,              \
    float radial_radius
#define REGION_ARGS                                                    \
    region_top, region_bottom, region_left, region_right, radial_cx,   \
    radial_cy, radial_radius

static const int BLUR_PASSES = 3;
static const int SHARPEN_MIN_RADIUS = 1;
static const int SHARPEN_MAX_RADIUS = 10;

static int clamp_sharpen_radius(int radius) {
    if (radius < SHARPEN_MIN_RADIUS) return SHARPEN_MIN_RADIUS;
    if (radius > SHARPEN_MAX_RADIUS) return SHARPEN_MAX_RADIUS;
    return radius;
}

// 3 passes of box blur for Gaussian approximation.
static int blur_pixels(uint8_t* pixels, int w, int h, int channels,
                       int radius, REGION_PARAMS) {
    int pixel_count = w * h * channels;
    uint8_t* tmp = (uint8_t*)malloc(pixel_count);
    if (tmp == NULL) return EDIT_ERROR_ALLOC_FAILED;

    for (int pass = 0; pass < BLUR_PASSES; pass++) {
        box_blur_horizontal(pixels, tmp, w, h, channels, radius, REGION_ARGS);
        box_blur_vertical(tmp, pixels, w, h, channels, radius, REGION_ARGS);
    }

    free(tmp);
    return EDIT_SUCCESS;
}

// intensity must already be clamped to 0.0-1.0.
static void sepia_pixels(uint8_t* pixels, int w, int h, int channels,
                         float intensity, REGION_PARAMS) {
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            if (!in_region(x, y, w, h, REGION_ARGS)) continue;

            int idx = (y * w + x) * channels;
            int r = pixels[idx];
            int g = pixels[idx + 1];
            int b = pixels[idx + 2];

            int sr = clamp255((int)(0.393f * r + 0.769f * g + 0.189f * b));
            int sg = clamp255((int)(0.349f * r + 0.686f * g + 0.168f * b));
            int sb = clamp255((int)(0.272f * r + 0.534f * g + 0.131f * b));

            pixels[idx]     = (uint8_t)(r + (sr - r) * intensity);
            pixels[idx + 1] = (uint8_t)(g + (sg - g) * intensity);
            pixels[idx + 2] = (uint8_t)(b + (sb - b) * intensity);
        }
    }
}

static void saturation_pixels(uint8_t* pixels, int w, int h, int channels,
                              float factor, REGION_PARAMS) {
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            if (!in_region(x, y, w, h, REGION_ARGS)) continue;

            int idx = (y * w + x) * channels;
            float r = pixels[idx];
            float g = pixels[idx + 1];
            float b = pixels[idx + 2];

            float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;

            pixels[idx]     = (uint8_t)clamp255((int)(lum + factor * (r - lum)));
            pixels[idx + 1] = (uint8_t)clamp255((int)(lum + factor * (g - lum)));
            pixels[idx + 2] = (uint8_t)clamp255((int)(lum + factor * (b - lum)));
        }
    }
}

// factor must already be clamped to -1.0-1.0.
static void brightness_pixels(uint8_t* pixels, int w, int h, int channels,
                              float factor, REGION_PARAMS) {
    int adjustment = (int)(factor * 255.0f);

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            if (!in_region(x, y, w, h, REGION_ARGS)) continue;

            int idx = (y * w + x) * channels;
            pixels[idx]     = (uint8_t)clamp255(pixels[idx] + adjustment);
            pixels[idx + 1] = (uint8_t)clamp255(pixels[idx + 1] + adjustment);
            pixels[idx + 2] = (uint8_t)clamp255(pixels[idx + 2] + adjustment);
        }
    }
}

static void contrast_pixels(uint8_t* pixels, int w, int h, int channels,
                            float factor, REGION_PARAMS) {
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            if (!in_region(x, y, w, h, REGION_ARGS)) continue;

            int idx = (y * w + x) * channels;
            for (int c = 0; c < 3; c++) {
                float val = pixels[idx + c] / 255.0f;
                val = (val - 0.5f) * factor + 0.5f;
                pixels[idx + c] = (uint8_t)clamp255((int)(val * 255.0f));
            }
        }
    }
}

// Unsharp mask. radius must already be clamped with clamp_sharpen_radius.
static int sharpen_pixels(uint8_t* pixels, int w, int h, int channels,
                          float amount, int radius, REGION_PARAMS) {
    int pixel_count = w * h * channels;

    uint8_t* blurred = (uint8_t*)malloc(pixel_count);
    uint8_t* tmp = (uint8_t*)malloc(pixel_count);
    if (blurred == NULL || tmp == NULL) {
        free(blurred);
        free(tmp);
        return EDIT_ERROR_ALLOC_FAILED;
    }

    memcpy(blurred, pixels, pixel_count);

    // Blur the copy (full image, region is applied only when compositing)
    for (int pass = 0; pass < BLUR_PASSES; pass++) {
        box_blur_horizontal(blurred, tmp, w, h, channels, radius,
                            0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        box_blur_vertical(tmp, blurred, w, h, channels, radius,
                          0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    }

    free(tmp);

    // Unsharp mask: result = original + amount * (original - blurred)
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            if (!in_region(x, y, w, h, REGION_ARGS)) continue;

            int idx = (y * w + x) * channels;
            for (int c = 0; c < 3; c++) {
                int diff = pixels[idx + c] - blurred[idx + c];
                int val = pixels[idx + c] + (int)(amount * diff);
                pixels[idx + c] = (uint8_t)clamp255(val);
            }
        }
    }

    free(blurred);
    return EDIT_SUCCESS;
}

static void grayscale_pixels(uint8_t* pixels, int w, int h, int channels,
                             REGION_PARAMS) {
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            if (!in_region(x, y, w, h, REGION_ARGS)) continue;

            int idx = (y * w + x) * channels;
            float r = pixels[idx];
            float g = pixels[idx + 1];
            float b = pixels[idx + 2];

            uint8_t gray = (uint8_t)clamp255(
                (int)(0.2126f * r + 0.7152f * g + 0.0722f * b));

            pixels[idx]     = gray;
            pixels[idx + 1] = gray;
            pixels[idx + 2] = gray;
        }
    }
}

// Encodes pixels in the input's format and frees them, whatever the outcome.
static int finish_edit(uint8_t* pixels, int w, int h, int channels,
                       int png_format, int quality, int filter_result,
                       uint8_t** output_data, int* output_size) {
    int err = filter_result;
    if (err == EDIT_SUCCESS) {
        err = encode_output(pixels, w, h, channels, png_format, quality,
                            output_data, output_size);
    }
    stbi_image_free(pixels);
    return err;
}

#define CHECK_EDIT_ARGS()                                              \
    do {                                                               \
        if (input_data == NULL || output_data == NULL ||               \
            output_size == NULL) {                                     \
            return EDIT_ERROR_NULL_INPUT;                              \
        }                                                              \
        if (input_size <= 0) return EDIT_ERROR_INVALID_DIMS;           \
    } while (0)

#define DECODE_OR_FAIL()                                               \
    int png_format = is_png(input_data, input_size);                   \
    int w, h, channels;                                                \
    uint8_t* pixels = decode_image(input_data, input_size, &w, &h,     \
                                   &channels);                         \
    if (pixels == NULL) return EDIT_ERROR_DECODE_FAILED

// ============================================================================
// Blur filter
// ============================================================================

FFI_EXPORT int image_edit_blur(
    const uint8_t* input_data,
    int input_size,
    int radius,
    REGION_PARAMS,
    uint8_t** output_data,
    int* output_size,
    int quality
) {
    CHECK_EDIT_ARGS();
    if (radius < 1) return EDIT_ERROR_INVALID_PARAM;

    DECODE_OR_FAIL();
    int result = blur_pixels(pixels, w, h, channels, radius, REGION_ARGS);
    return finish_edit(pixels, w, h, channels, png_format, quality, result,
                       output_data, output_size);
}

// ============================================================================
// Sepia filter
// ============================================================================

FFI_EXPORT int image_edit_sepia(
    const uint8_t* input_data,
    int input_size,
    float intensity,
    REGION_PARAMS,
    uint8_t** output_data,
    int* output_size,
    int quality
) {
    CHECK_EDIT_ARGS();

    DECODE_OR_FAIL();
    sepia_pixels(pixels, w, h, channels, clampf(intensity, 0.0f, 1.0f),
                 REGION_ARGS);
    return finish_edit(pixels, w, h, channels, png_format, quality,
                       EDIT_SUCCESS, output_data, output_size);
}

// ============================================================================
// Saturation filter
// ============================================================================

FFI_EXPORT int image_edit_saturation(
    const uint8_t* input_data,
    int input_size,
    float factor,
    REGION_PARAMS,
    uint8_t** output_data,
    int* output_size,
    int quality
) {
    CHECK_EDIT_ARGS();

    DECODE_OR_FAIL();
    saturation_pixels(pixels, w, h, channels, factor, REGION_ARGS);
    return finish_edit(pixels, w, h, channels, png_format, quality,
                       EDIT_SUCCESS, output_data, output_size);
}

// ============================================================================
// Brightness filter
// ============================================================================

FFI_EXPORT int image_edit_brightness(
    const uint8_t* input_data,
    int input_size,
    float factor,
    REGION_PARAMS,
    uint8_t** output_data,
    int* output_size,
    int quality
) {
    CHECK_EDIT_ARGS();

    DECODE_OR_FAIL();
    brightness_pixels(pixels, w, h, channels, clampf(factor, -1.0f, 1.0f),
                      REGION_ARGS);
    return finish_edit(pixels, w, h, channels, png_format, quality,
                       EDIT_SUCCESS, output_data, output_size);
}

// ============================================================================
// Contrast filter
// ============================================================================

FFI_EXPORT int image_edit_contrast(
    const uint8_t* input_data,
    int input_size,
    float factor,
    REGION_PARAMS,
    uint8_t** output_data,
    int* output_size,
    int quality
) {
    CHECK_EDIT_ARGS();

    DECODE_OR_FAIL();
    contrast_pixels(pixels, w, h, channels, factor, REGION_ARGS);
    return finish_edit(pixels, w, h, channels, png_format, quality,
                       EDIT_SUCCESS, output_data, output_size);
}

// ============================================================================
// Sharpen filter (unsharp mask)
// ============================================================================

FFI_EXPORT int image_edit_sharpen(
    const uint8_t* input_data,
    int input_size,
    float amount,
    int radius,
    REGION_PARAMS,
    uint8_t** output_data,
    int* output_size,
    int quality
) {
    CHECK_EDIT_ARGS();

    DECODE_OR_FAIL();
    int result = sharpen_pixels(pixels, w, h, channels, amount,
                                clamp_sharpen_radius(radius), REGION_ARGS);
    return finish_edit(pixels, w, h, channels, png_format, quality, result,
                       output_data, output_size);
}

// ============================================================================
// Grayscale filter
// ============================================================================

FFI_EXPORT int image_edit_grayscale(
    const uint8_t* input_data,
    int input_size,
    REGION_PARAMS,
    uint8_t** output_data,
    int* output_size,
    int quality
) {
    CHECK_EDIT_ARGS();

    DECODE_OR_FAIL();
    grayscale_pixels(pixels, w, h, channels, REGION_ARGS);
    return finish_edit(pixels, w, h, channels, png_format, quality,
                       EDIT_SUCCESS, output_data, output_size);
}

// ============================================================================
// Filter chain (decode once, apply every filter, encode once)
// ============================================================================

static const float* chain_op_params(const float* op_params, int index) {
    return op_params + (size_t)index * EDIT_CHAIN_PARAM_COUNT;
}

// Same parameter checks the single-filter functions make before decoding.
static int check_chain_op(int op_type, const float* params) {
    switch (op_type) {
        case EDIT_OP_BLUR:
            return (int)params[EDIT_CHAIN_PARAM_VALUE] < 1
                       ? EDIT_ERROR_INVALID_PARAM
                       : EDIT_SUCCESS;
        case EDIT_OP_SEPIA:
        case EDIT_OP_SATURATION:
        case EDIT_OP_BRIGHTNESS:
        case EDIT_OP_CONTRAST:
        case EDIT_OP_SHARPEN:
        case EDIT_OP_GRAYSCALE:
            return EDIT_SUCCESS;
        default:
            return EDIT_ERROR_INVALID_PARAM;
    }
}

static int apply_chain_op(uint8_t* pixels, int w, int h, int channels,
                          int op_type, const float* params) {
    float value = params[EDIT_CHAIN_PARAM_VALUE];
    float region_top = params[EDIT_CHAIN_PARAM_REGION_TOP];
    float region_bottom = params[EDIT_CHAIN_PARAM_REGION_BOTTOM];
    float region_left = params[EDIT_CHAIN_PARAM_REGION_LEFT];
    float region_right = params[EDIT_CHAIN_PARAM_REGION_RIGHT];
    float radial_cx = params[EDIT_CHAIN_PARAM_RADIAL_CX];
    float radial_cy = params[EDIT_CHAIN_PARAM_RADIAL_CY];
    float radial_radius = params[EDIT_CHAIN_PARAM_RADIAL_RADIUS];

    switch (op_type) {
        case EDIT_OP_BLUR:
            return blur_pixels(pixels, w, h, channels, (int)value,
                               REGION_ARGS);
        case EDIT_OP_SEPIA:
            sepia_pixels(pixels, w, h, channels, clampf(value, 0.0f, 1.0f),
                         REGION_ARGS);
            return EDIT_SUCCESS;
        case EDIT_OP_SATURATION:
            saturation_pixels(pixels, w, h, channels, value, REGION_ARGS);
            return EDIT_SUCCESS;
        case EDIT_OP_BRIGHTNESS:
            brightness_pixels(pixels, w, h, channels,
                              clampf(value, -1.0f, 1.0f), REGION_ARGS);
            return EDIT_SUCCESS;
        case EDIT_OP_CONTRAST:
            contrast_pixels(pixels, w, h, channels, value, REGION_ARGS);
            return EDIT_SUCCESS;
        case EDIT_OP_SHARPEN:
            return sharpen_pixels(
                pixels, w, h, channels, value,
                clamp_sharpen_radius(
                    (int)params[EDIT_CHAIN_PARAM_SHARPEN_RADIUS]),
                REGION_ARGS);
        case EDIT_OP_GRAYSCALE:
            grayscale_pixels(pixels, w, h, channels, REGION_ARGS);
            return EDIT_SUCCESS;
        default:
            return EDIT_ERROR_INVALID_PARAM;
    }
}

FFI_EXPORT int image_edit_apply_chain(
    const uint8_t* input_data,
    int input_size,
    const int32_t* op_types,
    const float* op_params,
    int op_count,
    uint8_t** output_data,
    int* output_size,
    int quality
) {
    CHECK_EDIT_ARGS();
    if (op_types == NULL || op_params == NULL) return EDIT_ERROR_NULL_INPUT;
    if (op_count < 1 || op_count > EDIT_CHAIN_MAX_OPS) {
        return EDIT_ERROR_INVALID_PARAM;
    }

    // Errors match running the filters one by one: the first filter checks
    // its parameters before decoding, the others only after.
    int err = check_chain_op(op_types[0], chain_op_params(op_params, 0));
    if (err != EDIT_SUCCESS) return err;

    DECODE_OR_FAIL();

    for (int i = 1; i < op_count && err == EDIT_SUCCESS; i++) {
        err = check_chain_op(op_types[i], chain_op_params(op_params, i));
    }
    for (int i = 0; i < op_count && err == EDIT_SUCCESS; i++) {
        err = apply_chain_op(pixels, w, h, channels, op_types[i],
                             chain_op_params(op_params, i));
    }

    return finish_edit(pixels, w, h, channels, png_format, quality, err,
                       output_data, output_size);
}

// ============================================================================
// Memory management
// ============================================================================

FFI_EXPORT void image_edit_free_buffer(uint8_t* buffer) {
    if (buffer != NULL) {
        free(buffer);
    }
}
