import 'dart:ffi';
import 'dart:isolate';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';
import 'package:flutter_bicubic_resize/flutter_bicubic_resize.dart'
    hide ImageFormat;

import 'dart:io';
import 'dart:math' as math;

import 'chain_encoding.dart';
import 'edit_operation.dart';
import 'enums.dart';
import 'exceptions.dart';
import 'native_bindings.dart';

// ============================================================================
// Helper: throw if native result indicates error
// ============================================================================

void _throwIfError(int result) {
  if (result != 0) {
    throw NativeEditException(result);
  }
}

/// High-performance native image editor with region-based effects.
///
/// All methods are static. Each filter has a sync and async (Isolate) variant.
/// The async variants run in a separate isolate to avoid blocking the UI thread.
///
/// Supports two region types:
/// - [EditRegion] — rectangular region defined by edge percentages
/// - [RadialRegion] — circular region defined by center position and radius
///
/// When [radialRegion] is provided, [region] is ignored.
///
/// ```dart
/// // Blur entire image
/// final blurred = FastImageEditor.blur(bytes: imageBytes, radius: 15);
///
/// // Sepia on top 30% only
/// final sepia = FastImageEditor.sepia(
///   bytes: imageBytes,
///   region: EditRegion(top: 0.3),
/// );
///
/// // Blur a circle in the center
/// final radialBlur = FastImageEditor.blur(
///   bytes: imageBytes,
///   radius: 20,
///   radialRegion: RadialRegion(centerX: 0.0, centerY: 0.0, radius: 0.3),
/// );
/// ```
class FastImageEditor {
  // ============================================================================
  // Format detection
  // ============================================================================

  /// Detect the image format from raw bytes.
  ///
  /// Returns the detected [ImageFormat] or `null` if the format is not supported.
  static ImageFormat? detectFormat(Uint8List bytes) {
    if (bytes.length < 4) return null;

    // JPEG: starts with FF D8 FF
    if (bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
      return ImageFormat.jpeg;
    }

    // PNG: starts with 89 50 4E 47
    if (bytes[0] == 0x89 &&
        bytes[1] == 0x50 &&
        bytes[2] == 0x4E &&
        bytes[3] == 0x47) {
      return ImageFormat.png;
    }

    return null;
  }

  // ============================================================================
  // Internal helper: call native filter function
  // ============================================================================

  static Uint8List _callNative({
    required Uint8List bytes,
    required int Function(
      Pointer<Uint8> inputData,
      int inputSize,
      Pointer<Pointer<Uint8>> outputData,
      Pointer<Int32> outputSize,
    ) nativeCall,
  }) {
    final inputPtr = calloc<Uint8>(bytes.length);
    final outputDataPtr = calloc<Pointer<Uint8>>();
    final outputSizePtr = calloc<Int32>();

    try {
      inputPtr.asTypedList(bytes.length).setAll(0, bytes);

      final result = nativeCall(
        inputPtr,
        bytes.length,
        outputDataPtr,
        outputSizePtr,
      );

      _throwIfError(result);

      final outputData = outputDataPtr.value;
      final outputSize = outputSizePtr.value;

      final resultBytes = Uint8List.fromList(
        outputData.asTypedList(outputSize),
      );

      NativeBindings.instance.freeBuffer(outputData);

      return resultBytes;
    } finally {
      calloc.free(inputPtr);
      calloc.free(outputDataPtr);
      calloc.free(outputSizePtr);
    }
  }

  // ============================================================================
  // Blur
  // ============================================================================

  /// Apply blur effect to an image.
  ///
  /// Uses box blur with 3 passes for Gaussian approximation.
  ///
  /// [bytes] - JPEG or PNG image data.
  /// [radius] - Blur radius in pixels (must be >= 1).
  /// [region] - Rectangular region to apply the effect to. Null = entire image.
  /// [radialRegion] - Circular region. When provided, [region] is ignored.
  /// [quality] - JPEG output quality (1-100, default 90). Ignored for PNG.
  static Uint8List blur({
    required Uint8List bytes,
    int radius = 10,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    final r = region ?? EditRegion.full;
    final rcx = radialRegion?.centerX ?? 0.0;
    final rcy = radialRegion?.centerY ?? 0.0;
    final rr = radialRegion?.radius ?? 0.0;
    return _callNative(
      bytes: bytes,
      nativeCall: (inputPtr, inputSize, outputDataPtr, outputSizePtr) {
        return NativeBindings.instance.imageEditBlur(
          inputPtr,
          inputSize,
          radius,
          r.top,
          r.bottom,
          r.left,
          r.right,
          rcx,
          rcy,
          rr,
          outputDataPtr,
          outputSizePtr,
          quality,
        );
      },
    );
  }

  /// Async version of [blur]. Runs in a separate isolate.
  static Future<Uint8List> blurAsync({
    required Uint8List bytes,
    int radius = 10,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    return Isolate.run(
      () => blur(
        bytes: bytes,
        radius: radius,
        region: region,
        radialRegion: radialRegion,
        quality: quality,
      ),
    );
  }

  // ============================================================================
  // Sepia
  // ============================================================================

  /// Apply sepia tone filter to an image.
  ///
  /// [bytes] - JPEG or PNG image data.
  /// [intensity] - Sepia intensity (0.0 = original, 1.0 = full sepia).
  /// [region] - Rectangular region. Null = entire image.
  /// [radialRegion] - Circular region. When provided, [region] is ignored.
  /// [quality] - JPEG output quality (1-100, default 90). Ignored for PNG.
  static Uint8List sepia({
    required Uint8List bytes,
    double intensity = 1.0,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    final r = region ?? EditRegion.full;
    final rcx = radialRegion?.centerX ?? 0.0;
    final rcy = radialRegion?.centerY ?? 0.0;
    final rr = radialRegion?.radius ?? 0.0;
    return _callNative(
      bytes: bytes,
      nativeCall: (inputPtr, inputSize, outputDataPtr, outputSizePtr) {
        return NativeBindings.instance.imageEditSepia(
          inputPtr,
          inputSize,
          intensity,
          r.top,
          r.bottom,
          r.left,
          r.right,
          rcx,
          rcy,
          rr,
          outputDataPtr,
          outputSizePtr,
          quality,
        );
      },
    );
  }

  /// Async version of [sepia]. Runs in a separate isolate.
  static Future<Uint8List> sepiaAsync({
    required Uint8List bytes,
    double intensity = 1.0,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    return Isolate.run(
      () => sepia(
        bytes: bytes,
        intensity: intensity,
        region: region,
        radialRegion: radialRegion,
        quality: quality,
      ),
    );
  }

  // ============================================================================
  // Saturation
  // ============================================================================

  /// Adjust color saturation of an image.
  ///
  /// [bytes] - JPEG or PNG image data.
  /// [factor] - Saturation factor (0.0 = grayscale, 1.0 = original, 2.0 = double).
  /// [region] - Rectangular region. Null = entire image.
  /// [radialRegion] - Circular region. When provided, [region] is ignored.
  /// [quality] - JPEG output quality (1-100, default 90). Ignored for PNG.
  static Uint8List saturation({
    required Uint8List bytes,
    required double factor,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    final r = region ?? EditRegion.full;
    final rcx = radialRegion?.centerX ?? 0.0;
    final rcy = radialRegion?.centerY ?? 0.0;
    final rr = radialRegion?.radius ?? 0.0;
    return _callNative(
      bytes: bytes,
      nativeCall: (inputPtr, inputSize, outputDataPtr, outputSizePtr) {
        return NativeBindings.instance.imageEditSaturation(
          inputPtr,
          inputSize,
          factor,
          r.top,
          r.bottom,
          r.left,
          r.right,
          rcx,
          rcy,
          rr,
          outputDataPtr,
          outputSizePtr,
          quality,
        );
      },
    );
  }

  /// Async version of [saturation]. Runs in a separate isolate.
  static Future<Uint8List> saturationAsync({
    required Uint8List bytes,
    required double factor,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    return Isolate.run(
      () => saturation(
        bytes: bytes,
        factor: factor,
        region: region,
        radialRegion: radialRegion,
        quality: quality,
      ),
    );
  }

  // ============================================================================
  // Brightness
  // ============================================================================

  /// Adjust brightness of an image.
  ///
  /// [bytes] - JPEG or PNG image data.
  /// [factor] - Brightness factor (-1.0 to 1.0, 0.0 = no change).
  /// [region] - Rectangular region. Null = entire image.
  /// [radialRegion] - Circular region. When provided, [region] is ignored.
  /// [quality] - JPEG output quality (1-100, default 90). Ignored for PNG.
  static Uint8List brightness({
    required Uint8List bytes,
    required double factor,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    final r = region ?? EditRegion.full;
    final rcx = radialRegion?.centerX ?? 0.0;
    final rcy = radialRegion?.centerY ?? 0.0;
    final rr = radialRegion?.radius ?? 0.0;
    return _callNative(
      bytes: bytes,
      nativeCall: (inputPtr, inputSize, outputDataPtr, outputSizePtr) {
        return NativeBindings.instance.imageEditBrightness(
          inputPtr,
          inputSize,
          factor,
          r.top,
          r.bottom,
          r.left,
          r.right,
          rcx,
          rcy,
          rr,
          outputDataPtr,
          outputSizePtr,
          quality,
        );
      },
    );
  }

  /// Async version of [brightness]. Runs in a separate isolate.
  static Future<Uint8List> brightnessAsync({
    required Uint8List bytes,
    required double factor,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    return Isolate.run(
      () => brightness(
        bytes: bytes,
        factor: factor,
        region: region,
        radialRegion: radialRegion,
        quality: quality,
      ),
    );
  }

  // ============================================================================
  // Contrast
  // ============================================================================

  /// Adjust contrast of an image.
  ///
  /// [bytes] - JPEG or PNG image data.
  /// [factor] - Contrast factor (0.0 to 2.0, 1.0 = original).
  /// [region] - Rectangular region. Null = entire image.
  /// [radialRegion] - Circular region. When provided, [region] is ignored.
  /// [quality] - JPEG output quality (1-100, default 90). Ignored for PNG.
  static Uint8List contrast({
    required Uint8List bytes,
    required double factor,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    final r = region ?? EditRegion.full;
    final rcx = radialRegion?.centerX ?? 0.0;
    final rcy = radialRegion?.centerY ?? 0.0;
    final rr = radialRegion?.radius ?? 0.0;
    return _callNative(
      bytes: bytes,
      nativeCall: (inputPtr, inputSize, outputDataPtr, outputSizePtr) {
        return NativeBindings.instance.imageEditContrast(
          inputPtr,
          inputSize,
          factor,
          r.top,
          r.bottom,
          r.left,
          r.right,
          rcx,
          rcy,
          rr,
          outputDataPtr,
          outputSizePtr,
          quality,
        );
      },
    );
  }

  /// Async version of [contrast]. Runs in a separate isolate.
  static Future<Uint8List> contrastAsync({
    required Uint8List bytes,
    required double factor,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    return Isolate.run(
      () => contrast(
        bytes: bytes,
        factor: factor,
        region: region,
        radialRegion: radialRegion,
        quality: quality,
      ),
    );
  }

  // ============================================================================
  // Sharpen
  // ============================================================================

  /// Sharpen an image using unsharp mask.
  ///
  /// [bytes] - JPEG or PNG image data.
  /// [amount] - Sharpening amount (0.0-5.0, default 1.0).
  /// [radius] - Blur radius for unsharp mask (1-10, default 1).
  /// [region] - Rectangular region. Null = entire image.
  /// [radialRegion] - Circular region. When provided, [region] is ignored.
  /// [quality] - JPEG output quality (1-100, default 90). Ignored for PNG.
  static Uint8List sharpen({
    required Uint8List bytes,
    double amount = 1.0,
    int radius = 1,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    final r = region ?? EditRegion.full;
    final rcx = radialRegion?.centerX ?? 0.0;
    final rcy = radialRegion?.centerY ?? 0.0;
    final rr = radialRegion?.radius ?? 0.0;
    return _callNative(
      bytes: bytes,
      nativeCall: (inputPtr, inputSize, outputDataPtr, outputSizePtr) {
        return NativeBindings.instance.imageEditSharpen(
          inputPtr,
          inputSize,
          amount,
          radius,
          r.top,
          r.bottom,
          r.left,
          r.right,
          rcx,
          rcy,
          rr,
          outputDataPtr,
          outputSizePtr,
          quality,
        );
      },
    );
  }

  /// Async version of [sharpen]. Runs in a separate isolate.
  static Future<Uint8List> sharpenAsync({
    required Uint8List bytes,
    double amount = 1.0,
    int radius = 1,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    return Isolate.run(
      () => sharpen(
        bytes: bytes,
        amount: amount,
        radius: radius,
        region: region,
        radialRegion: radialRegion,
        quality: quality,
      ),
    );
  }

  // ============================================================================
  // Grayscale
  // ============================================================================

  /// Convert an image to grayscale.
  ///
  /// Uses luminance formula: 0.2126R + 0.7152G + 0.0722B.
  ///
  /// [bytes] - JPEG or PNG image data.
  /// [region] - Rectangular region. Null = entire image.
  /// [radialRegion] - Circular region. When provided, [region] is ignored.
  /// [quality] - JPEG output quality (1-100, default 90). Ignored for PNG.
  static Uint8List grayscale({
    required Uint8List bytes,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    final r = region ?? EditRegion.full;
    final rcx = radialRegion?.centerX ?? 0.0;
    final rcy = radialRegion?.centerY ?? 0.0;
    final rr = radialRegion?.radius ?? 0.0;
    return _callNative(
      bytes: bytes,
      nativeCall: (inputPtr, inputSize, outputDataPtr, outputSizePtr) {
        return NativeBindings.instance.imageEditGrayscale(
          inputPtr,
          inputSize,
          r.top,
          r.bottom,
          r.left,
          r.right,
          rcx,
          rcy,
          rr,
          outputDataPtr,
          outputSizePtr,
          quality,
        );
      },
    );
  }

  /// Async version of [grayscale]. Runs in a separate isolate.
  static Future<Uint8List> grayscaleAsync({
    required Uint8List bytes,
    EditRegion? region,
    RadialRegion? radialRegion,
    int quality = 90,
  }) {
    return Isolate.run(
      () => grayscale(
        bytes: bytes,
        region: region,
        radialRegion: radialRegion,
        quality: quality,
      ),
    );
  }

  // ============================================================================
  // Resize (via flutter_bicubic_resize)
  // ============================================================================

  /// Resize an image using high-quality bicubic interpolation.
  ///
  /// Automatically detects JPEG/PNG format and preserves it.
  /// Powered by [flutter_bicubic_resize](https://pub.dev/packages/flutter_bicubic_resize).
  ///
  /// [bytes] - JPEG or PNG image data.
  /// [outputWidth] - Target width in pixels.
  /// [outputHeight] - Target height in pixels.
  /// [quality] - JPEG output quality (1-100, default 95). Ignored for PNG.
  /// [compressionLevel] - PNG compression level (0-9, default 6). Ignored for JPEG.
  /// [filter] - Bicubic filter type (default: catmullRom).
  /// [edgeMode] - Edge handling mode (default: clamp).
  /// [crop] - Crop factor (1.0 = no crop, > 1.0 = zoom in).
  /// [cropAnchor] - Anchor point for cropping (default: center).
  /// [cropAspectRatio] - Aspect ratio mode for cropping.
  /// [aspectRatioWidth] - Custom aspect ratio width (when cropAspectRatio = custom).
  /// [aspectRatioHeight] - Custom aspect ratio height (when cropAspectRatio = custom).
  static Uint8List resize({
    required Uint8List bytes,
    required int outputWidth,
    required int outputHeight,
    int quality = 95,
    int compressionLevel = 6,
    BicubicFilter filter = BicubicFilter.catmullRom,
    EdgeMode edgeMode = EdgeMode.clamp,
    double crop = 1.0,
    CropAnchor cropAnchor = CropAnchor.center,
    CropAspectRatio cropAspectRatio = CropAspectRatio.square,
    double aspectRatioWidth = 1.0,
    double aspectRatioHeight = 1.0,
  }) {
    return BicubicResizer.resize(
      bytes: bytes,
      outputWidth: outputWidth,
      outputHeight: outputHeight,
      quality: quality,
      compressionLevel: compressionLevel,
      filter: filter,
      edgeMode: edgeMode,
      crop: crop,
      cropAnchor: cropAnchor,
      cropAspectRatio: cropAspectRatio,
      aspectRatioWidth: aspectRatioWidth,
      aspectRatioHeight: aspectRatioHeight,
    );
  }

  /// Async version of [resize]. Runs in a separate isolate.
  static Future<Uint8List> resizeAsync({
    required Uint8List bytes,
    required int outputWidth,
    required int outputHeight,
    int quality = 95,
    int compressionLevel = 6,
    BicubicFilter filter = BicubicFilter.catmullRom,
    EdgeMode edgeMode = EdgeMode.clamp,
    double crop = 1.0,
    CropAnchor cropAnchor = CropAnchor.center,
    CropAspectRatio cropAspectRatio = CropAspectRatio.square,
    double aspectRatioWidth = 1.0,
    double aspectRatioHeight = 1.0,
  }) {
    return BicubicResizer.resizeAsync(
      bytes: bytes,
      outputWidth: outputWidth,
      outputHeight: outputHeight,
      quality: quality,
      compressionLevel: compressionLevel,
      filter: filter,
      edgeMode: edgeMode,
      crop: crop,
      cropAnchor: cropAnchor,
      cropAspectRatio: cropAspectRatio,
      aspectRatioWidth: aspectRatioWidth,
      aspectRatioHeight: aspectRatioHeight,
    );
  }

  // ============================================================================
  // Operation chains
  // ============================================================================

  /// Applies [operations] to [bytes] in order and returns the result.
  ///
  /// ```dart
  /// const vintage = <EditOperation>[
  ///   SepiaOperation(intensity: 0.7),
  ///   ContrastOperation(factor: 1.2),
  /// ];
  ///
  /// final edited = FastImageEditor.applyAll(bytes: photo, operations: vintage);
  /// ```
  ///
  /// An empty list returns [bytes] unchanged. Each operation is its own
  /// native decode/filter/encode round trip, so put a [ResizeOperation]
  /// first when there is one: everything after it then works on fewer
  /// pixels.
  ///
  /// Set [fuseFilters] to `true` to run consecutive filters (everything but
  /// [ResizeOperation]) in one native call that decodes once and encodes
  /// once. Each filter produces the same pixels as on its own, so a PNG
  /// result is byte-identical; a JPEG result skips the lossy re-encode
  /// between filters, so it is closer to the original and, for a chain of
  /// colour filters on a 12 MP photo, about 3x faster. The fused encode
  /// uses the [EditOperation.quality] of the last filter in each run, the
  /// value the final re-encode uses without fusing. A [ResizeOperation]
  /// still decodes and encodes on its own. Off by default, so existing
  /// output bytes do not change.
  ///
  /// ```dart
  /// final edited = FastImageEditor.applyAll(
  ///   bytes: photo,
  ///   operations: vintage,
  ///   fuseFilters: true,
  /// );
  /// ```
  ///
  /// Throws whatever the failing operation throws, with nothing partially
  /// applied returned.
  static Uint8List applyAll({
    required Uint8List bytes,
    required List<EditOperation> operations,
    bool fuseFilters = false,
  }) {
    if (!fuseFilters) {
      var current = bytes;
      for (final operation in operations) {
        current = operation.apply(current);
      }
      return current;
    }

    var current = bytes;
    final pending = <EditOperation>[];
    void flush() {
      if (pending.length == 1) {
        current = pending.single.apply(current);
      } else if (pending.isNotEmpty) {
        current = _applyFused(current, pending);
      }
      pending.clear();
    }

    for (final operation in operations) {
      if (operation is ResizeOperation) {
        flush();
        current = operation.apply(current);
      } else {
        pending.add(operation);
      }
    }
    flush();
    return current;
  }

  /// Runs [operations] (filters only, at least two) through
  /// `image_edit_apply_chain`: one decode, every filter, one encode.
  static Uint8List _applyFused(
    Uint8List bytes,
    List<EditOperation> operations,
  ) {
    final count = operations.length;
    final typesPtr = calloc<Int32>(count);
    final paramsPtr = calloc<Float>(count * chainParamCount);
    try {
      final types = typesPtr.asTypedList(count);
      final params = paramsPtr.asTypedList(count * chainParamCount);
      for (var i = 0; i < count; i++) {
        final row = encodeChainOperation(operations[i]);
        types[i] = row.type;
        params.setAll(i * chainParamCount, row.params);
      }
      return _callNative(
        bytes: bytes,
        nativeCall: (inputPtr, inputSize, outputDataPtr, outputSizePtr) {
          return NativeBindings.instance.imageEditApplyChain(
            inputPtr,
            inputSize,
            typesPtr,
            paramsPtr,
            count,
            outputDataPtr,
            outputSizePtr,
            operations.last.quality,
          );
        },
      );
    } finally {
      calloc.free(typesPtr);
      calloc.free(paramsPtr);
    }
  }

  /// Async version of [applyAll]. Runs the whole chain in one isolate.
  ///
  /// [fuseFilters] works as in [applyAll].
  ///
  /// One isolate for the chain rather than one per operation: the image
  /// bytes would otherwise be copied across isolate boundaries between
  /// every step.
  static Future<Uint8List> applyAllAsync({
    required Uint8List bytes,
    required List<EditOperation> operations,
    bool fuseFilters = false,
  }) {
    return Isolate.run(
      () => applyAll(
        bytes: bytes,
        operations: operations,
        fuseFilters: fuseFilters,
      ),
    );
  }

  // ============================================================================
  // Batch processing
  // ============================================================================

  /// Default number of images processed concurrently by [applyBatch].
  ///
  /// One isolate per CPU core minus one, so the UI isolate keeps a core to
  /// itself; always at least 1.
  static int get defaultBatchConcurrency {
    final cores = Platform.numberOfProcessors;
    return cores > 1 ? cores - 1 : 1;
  }

  /// Applies the same [operations] to every image, in parallel.
  ///
  /// Results keep the order of [images] regardless of which one finishes
  /// first. [concurrency] caps how many isolates run at once and defaults
  /// to [defaultBatchConcurrency]; [onProgress] fires on the calling
  /// isolate after each image completes.
  ///
  /// ```dart
  /// final thumbnails = await FastImageEditor.applyBatch(
  ///   images: pickedFiles,
  ///   operations: const [
  ///     ResizeOperation(outputWidth: 512, outputHeight: 512),
  ///     SharpenOperation(amount: 0.6),
  ///   ],
  ///   onProgress: (done, total) => setState(() => _progress = done / total),
  /// );
  /// ```
  ///
  /// The batch is fail-fast: the first image that fails completes the
  /// returned future with its exception.
  ///
  /// [fuseFilters] works as in [applyAll].
  ///
  /// Throws [ArgumentError] if [concurrency] is not positive.
  static Future<List<Uint8List>> applyBatch({
    required List<Uint8List> images,
    required List<EditOperation> operations,
    int? concurrency,
    void Function(int completed, int total)? onProgress,
    bool fuseFilters = false,
  }) async {
    final limit = concurrency ?? defaultBatchConcurrency;
    if (limit <= 0) {
      throw ArgumentError.value(limit, 'concurrency', 'must be positive');
    }
    final total = images.length;
    if (total == 0) {
      return <Uint8List>[];
    }

    final results = List<Uint8List?>.filled(total, null);
    final workerCount = math.min(limit, total);
    var next = 0;
    var completed = 0;

    Future<void> worker() async {
      while (true) {
        final index = next;
        if (index >= total) return;
        next = index + 1;
        final bytes = images[index];
        results[index] = await Isolate.run(
          () => applyAll(
            bytes: bytes,
            operations: operations,
            fuseFilters: fuseFilters,
          ),
        );
        completed++;
        onProgress?.call(completed, total);
      }
    }

    await Future.wait(List.generate(workerCount, (_) => worker()));
    return List<Uint8List>.from(results);
  }
}
