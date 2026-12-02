import 'dart:io';
import 'dart:typed_data';

import 'package:fast_image_editor/fast_image_editor.dart';
import 'package:fast_image_editor/src/chain_encoding.dart';
import 'package:flutter_test/flutter_test.dart';

/// Reads `#define <name> <int>` values from the native header, so the Dart
/// encoding is checked against the layout the C code actually reads.
Map<String, int> _headerDefines() {
  final header = File('src/image_edit.h').readAsStringSync();
  return {
    for (final match
        in RegExp(r'#define\s+(EDIT_\w+)\s+(-?\d+)').allMatches(header))
      match.group(1)!: int.parse(match.group(2)!),
  };
}

void main() {
  final defines = _headerDefines();
  int index(String name) => defines['EDIT_CHAIN_PARAM_$name']!;

  group('encodeChainOperation - op types', () {
    test('every filter maps to its EDIT_OP_* define', () {
      // Arrange
      const expected = <EditOperation, String>{
        BlurOperation(): 'EDIT_OP_BLUR',
        SepiaOperation(): 'EDIT_OP_SEPIA',
        SaturationOperation(factor: 1.0): 'EDIT_OP_SATURATION',
        BrightnessOperation(factor: 0.0): 'EDIT_OP_BRIGHTNESS',
        ContrastOperation(factor: 1.0): 'EDIT_OP_CONTRAST',
        SharpenOperation(): 'EDIT_OP_SHARPEN',
        GrayscaleOperation(): 'EDIT_OP_GRAYSCALE',
      };

      expected.forEach((operation, define) {
        // Act
        final row = encodeChainOperation(operation);

        // Assert
        expect(defines, contains(define));
        expect(row.type, defines[define], reason: operation.name);
      });
    });

    test('the row length matches EDIT_CHAIN_PARAM_COUNT', () {
      expect(chainParamCount, defines['EDIT_CHAIN_PARAM_COUNT']);
      expect(
        encodeChainOperation(const GrayscaleOperation()).params,
        hasLength(chainParamCount),
      );
    });

    test('resize is rejected, it is not a native filter', () {
      expect(
        () => encodeChainOperation(
          const ResizeOperation(outputWidth: 10, outputHeight: 10),
        ),
        throwsArgumentError,
      );
    });
  });

  group('encodeChainOperation - parameter layout', () {
    test('sharpen writes amount, radius and the rect region', () {
      // Arrange
      const operation = SharpenOperation(
        amount: 2.0,
        radius: 3,
        region: EditRegion(top: 0.1, bottom: 0.2, left: 0.3, right: 0.4),
      );

      // Act
      final params = encodeChainOperation(operation).params;

      // Assert
      expect(params[index('VALUE')], 2.0);
      expect(params[index('SHARPEN_RADIUS')], 3.0);
      expect(params[index('REGION_TOP')], 0.1);
      expect(params[index('REGION_BOTTOM')], 0.2);
      expect(params[index('REGION_LEFT')], 0.3);
      expect(params[index('REGION_RIGHT')], 0.4);
      expect(params[index('RADIAL_RADIUS')], 0.0);
    });

    test('blur writes its radius as the value and the radial region', () {
      const operation = BlurOperation(
        radius: 12,
        radialRegion: RadialRegion(centerX: -0.5, centerY: 0.25, radius: 0.3),
      );

      final params = encodeChainOperation(operation).params;

      expect(params[index('VALUE')], 12.0);
      expect(params[index('RADIAL_CX')], -0.5);
      expect(params[index('RADIAL_CY')], 0.25);
      expect(params[index('RADIAL_RADIUS')], 0.3);
    });

    test('a missing region means the full image, as in the filters', () {
      final params =
          encodeChainOperation(const SepiaOperation(intensity: 0.5)).params;

      expect(params[index('VALUE')], 0.5);
      for (final name in [
        'REGION_TOP',
        'REGION_BOTTOM',
        'REGION_LEFT',
        'REGION_RIGHT',
        'RADIAL_CX',
        'RADIAL_CY',
        'RADIAL_RADIUS',
      ]) {
        expect(params[index(name)], 0.0, reason: name);
      }
    });

    test('brightness, contrast and saturation write their factor', () {
      expect(
        encodeChainOperation(const BrightnessOperation(factor: -0.2))
            .params[index('VALUE')],
        -0.2,
      );
      expect(
        encodeChainOperation(const ContrastOperation(factor: 1.4))
            .params[index('VALUE')],
        1.4,
      );
      expect(
        encodeChainOperation(const SaturationOperation(factor: 0.3))
            .params[index('VALUE')],
        0.3,
      );
    });
  });

  group('FastImageEditor - fuseFilters', () {
    final bytes = Uint8List.fromList([1, 2, 3]);

    test('an empty chain returns the input unchanged', () {
      final result = FastImageEditor.applyAll(
        bytes: bytes,
        operations: const [],
        fuseFilters: true,
      );

      expect(identical(result, bytes), isTrue);
    });

    test('async and batch variants accept the flag', () async {
      final single = await FastImageEditor.applyAllAsync(
        bytes: bytes,
        operations: const [],
        fuseFilters: true,
      );
      final batch = await FastImageEditor.applyBatch(
        images: [bytes, bytes],
        operations: const [],
        fuseFilters: true,
      );

      expect(single, bytes);
      expect(batch, [bytes, bytes]);
    });

    test('applyBatch still validates concurrency with the flag', () {
      expect(
        FastImageEditor.applyBatch(
          images: [bytes],
          operations: const [],
          concurrency: 0,
          fuseFilters: true,
        ),
        throwsArgumentError,
      );
    });
  });
}
