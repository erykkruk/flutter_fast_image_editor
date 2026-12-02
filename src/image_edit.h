#ifndef FAST_IMAGE_EDITOR_H
#define FAST_IMAGE_EDITOR_H

#include <stdint.h>

#if defined(_WIN32)
#define FFI_EXPORT __declspec(dllexport)
#else
#define FFI_EXPORT __attribute__((visibility("default"))) __attribute__((used))
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Error codes
// ============================================================================

#define EDIT_SUCCESS              0
#define EDIT_ERROR_NULL_INPUT    -1
#define EDIT_ERROR_INVALID_DIMS  -2
#define EDIT_ERROR_DECODE_FAILED -3
#define EDIT_ERROR_ALLOC_FAILED  -4
#define EDIT_ERROR_ENCODE_FAILED -5
#define EDIT_ERROR_INVALID_PARAM -6

// ============================================================================
// Region parameters (shared by all filters)
//
// Rect region: top/bottom/left/right (0.0-1.0 percentages from edges)
//   All 0.0 = full image
//
// Radial region: center_x/center_y use Alignment convention:
//   center_x: -1.0 = left edge, 0.0 = center, 1.0 = right edge
//   center_y: -1.0 = top edge, 0.0 = center, 1.0 = bottom edge
//   radial_radius: 0.0-1.0 as fraction of image min(width, height)
//   When radial_radius > 0, rect region params are ignored.
// ============================================================================

// Apply blur effect (box blur, 3 passes for Gaussian approximation)
FFI_EXPORT int image_edit_blur(
    const uint8_t* input_data,
    int input_size,
    int radius,
    float region_top,
    float region_bottom,
    float region_left,
    float region_right,
    float radial_cx,
    float radial_cy,
    float radial_radius,
    uint8_t** output_data,
    int* output_size,
    int quality
);

// Apply sepia tone filter
// intensity: 0.0-1.0 (blend between original and sepia)
FFI_EXPORT int image_edit_sepia(
    const uint8_t* input_data,
    int input_size,
    float intensity,
    float region_top,
    float region_bottom,
    float region_left,
    float region_right,
    float radial_cx,
    float radial_cy,
    float radial_radius,
    uint8_t** output_data,
    int* output_size,
    int quality
);

// Adjust color saturation
// factor: 0.0 = grayscale, 1.0 = original, 2.0 = double saturation
FFI_EXPORT int image_edit_saturation(
    const uint8_t* input_data,
    int input_size,
    float factor,
    float region_top,
    float region_bottom,
    float region_left,
    float region_right,
    float radial_cx,
    float radial_cy,
    float radial_radius,
    uint8_t** output_data,
    int* output_size,
    int quality
);

// Adjust brightness
// factor: -1.0 to 1.0 (0.0 = no change)
FFI_EXPORT int image_edit_brightness(
    const uint8_t* input_data,
    int input_size,
    float factor,
    float region_top,
    float region_bottom,
    float region_left,
    float region_right,
    float radial_cx,
    float radial_cy,
    float radial_radius,
    uint8_t** output_data,
    int* output_size,
    int quality
);

// Adjust contrast
// factor: 0.0 to 2.0 (1.0 = original)
FFI_EXPORT int image_edit_contrast(
    const uint8_t* input_data,
    int input_size,
    float factor,
    float region_top,
    float region_bottom,
    float region_left,
    float region_right,
    float radial_cx,
    float radial_cy,
    float radial_radius,
    uint8_t** output_data,
    int* output_size,
    int quality
);

// Sharpen using unsharp mask
// amount: 0.0-5.0, radius: 1-10
FFI_EXPORT int image_edit_sharpen(
    const uint8_t* input_data,
    int input_size,
    float amount,
    int radius,
    float region_top,
    float region_bottom,
    float region_left,
    float region_right,
    float radial_cx,
    float radial_cy,
    float radial_radius,
    uint8_t** output_data,
    int* output_size,
    int quality
);

// Convert to grayscale
FFI_EXPORT int image_edit_grayscale(
    const uint8_t* input_data,
    int input_size,
    float region_top,
    float region_bottom,
    float region_left,
    float region_right,
    float radial_cx,
    float radial_cy,
    float radial_radius,
    uint8_t** output_data,
    int* output_size,
    int quality
);

// ============================================================================
// Filter chain
//
// Decodes the input once, applies op_count filters in order to the decoded
// pixels and encodes once, instead of one decode/encode per filter. Each
// filter gives byte-identical pixels to its single-filter function; a JPEG
// result differs from chaining those functions only by the lossy re-encodes
// it skips.
//
// op_types: op_count EDIT_OP_* values.
// op_params: op_count * EDIT_CHAIN_PARAM_COUNT floats, one row per filter,
//   indexed by EDIT_CHAIN_PARAM_*:
//   VALUE: blur radius, sepia intensity, saturation/brightness/contrast
//     factor or sharpen amount (unused for grayscale)
//   SHARPEN_RADIUS: sharpen radius (unused otherwise)
//   REGION_* / RADIAL_*: the region parameters described above
// quality: JPEG quality of the single final encode. Ignored for PNG.
//
// Returns EDIT_ERROR_INVALID_PARAM for an unknown op type, a blur radius
// below 1, or op_count outside 1..EDIT_CHAIN_MAX_OPS.
// ============================================================================

#define EDIT_OP_BLUR        0
#define EDIT_OP_SEPIA       1
#define EDIT_OP_SATURATION  2
#define EDIT_OP_BRIGHTNESS  3
#define EDIT_OP_CONTRAST    4
#define EDIT_OP_SHARPEN     5
#define EDIT_OP_GRAYSCALE   6

#define EDIT_CHAIN_PARAM_VALUE          0
#define EDIT_CHAIN_PARAM_SHARPEN_RADIUS 1
#define EDIT_CHAIN_PARAM_REGION_TOP     2
#define EDIT_CHAIN_PARAM_REGION_BOTTOM  3
#define EDIT_CHAIN_PARAM_REGION_LEFT    4
#define EDIT_CHAIN_PARAM_REGION_RIGHT   5
#define EDIT_CHAIN_PARAM_RADIAL_CX      6
#define EDIT_CHAIN_PARAM_RADIAL_CY      7
#define EDIT_CHAIN_PARAM_RADIAL_RADIUS  8
#define EDIT_CHAIN_PARAM_COUNT          9

#define EDIT_CHAIN_MAX_OPS 1024

FFI_EXPORT int image_edit_apply_chain(
    const uint8_t* input_data,
    int input_size,
    const int32_t* op_types,
    const float* op_params,
    int op_count,
    uint8_t** output_data,
    int* output_size,
    int quality
);

// Free native-allocated output buffer
FFI_EXPORT void image_edit_free_buffer(uint8_t* buffer);

#ifdef __cplusplus
}
#endif

#endif
