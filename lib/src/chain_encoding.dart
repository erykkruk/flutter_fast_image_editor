import 'edit_operation.dart';
import 'enums.dart';

/// Floats per filter in the native chain parameters
/// (`EDIT_CHAIN_PARAM_COUNT` in `image_edit.h`).
const int chainParamCount = 9;

// Op types, equal to the EDIT_OP_* defines in image_edit.h.
const int _opBlur = 0;
const int _opSepia = 1;
const int _opSaturation = 2;
const int _opBrightness = 3;
const int _opContrast = 4;
const int _opSharpen = 5;
const int _opGrayscale = 6;

/// One filter as `image_edit_apply_chain` reads it: an `EDIT_OP_*` [type]
/// and [chainParamCount] [params] laid out as the `EDIT_CHAIN_PARAM_*`
/// indices.
final class ChainRow {
  /// Creates a row from its parts.
  const ChainRow({required this.type, required this.params});

  /// The `EDIT_OP_*` value.
  final int type;

  /// Value, sharpen radius, rect region (top, bottom, left, right) and
  /// radial region (centre x, centre y, radius).
  final List<double> params;
}

/// Encodes a filter operation for the native chain.
///
/// Throws [ArgumentError] for a [ResizeOperation], which runs through
/// flutter_bicubic_resize instead.
ChainRow encodeChainOperation(EditOperation operation) {
  return switch (operation) {
    BlurOperation(:final radius, :final region, :final radialRegion) =>
      _row(_opBlur, radius.toDouble(), 0, region, radialRegion),
    SepiaOperation(:final intensity, :final region, :final radialRegion) =>
      _row(_opSepia, intensity, 0, region, radialRegion),
    SaturationOperation(:final factor, :final region, :final radialRegion) =>
      _row(_opSaturation, factor, 0, region, radialRegion),
    BrightnessOperation(:final factor, :final region, :final radialRegion) =>
      _row(_opBrightness, factor, 0, region, radialRegion),
    ContrastOperation(:final factor, :final region, :final radialRegion) =>
      _row(_opContrast, factor, 0, region, radialRegion),
    SharpenOperation(
      :final amount,
      :final radius,
      :final region,
      :final radialRegion,
    ) =>
      _row(_opSharpen, amount, radius.toDouble(), region, radialRegion),
    GrayscaleOperation(:final region, :final radialRegion) =>
      _row(_opGrayscale, 0, 0, region, radialRegion),
    ResizeOperation() => throw ArgumentError.value(
        operation,
        'operation',
        'resize is not a native chain filter',
      ),
  };
}

// Mirrors the region handling of the single-filter methods: a null region
// is the full image, a null radial region has radius 0 (off).
ChainRow _row(
  int type,
  double value,
  double sharpenRadius,
  EditRegion? region,
  RadialRegion? radialRegion,
) {
  final rect = region ?? EditRegion.full;
  return ChainRow(
    type: type,
    params: [
      value,
      sharpenRadius,
      rect.top,
      rect.bottom,
      rect.left,
      rect.right,
      radialRegion?.centerX ?? 0.0,
      radialRegion?.centerY ?? 0.0,
      radialRegion?.radius ?? 0.0,
    ],
  );
}
