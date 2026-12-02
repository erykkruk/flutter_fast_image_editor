# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.2.0] - 2026-12-02

### Added

- **Fused filter chains.** `applyAll`, `applyAllAsync` and `applyBatch` take an optional `fuseFilters` flag. With it, consecutive filters run in one native call (`image_edit_apply_chain`) that decodes once, applies every filter to the decoded pixels and encodes once. Before, every filter was its own decode and encode.
  - Speed: a chain of four colour filters on a 12 MP JPEG is about 3x faster. Sepia + contrast + sharpen is about 1.5x faster.
  - Quality: JPEG output skips the lossy re-encode between filters.
  - Same pixels: each filter computes exactly what it computes on its own, so PNG output is byte-identical.
  - A `ResizeOperation` still runs on its own and splits the chain.
  - Off by default, so existing output does not change.

### Fixed

- `BrightnessOperation` docs described `factor` as a multiplier with 1.0 as "no change". It is the same additive -1.0 to 1.0 offset as `FastImageEditor.brightness`, so 0.0 is no change and 1.0 turns the image white. Behaviour is unchanged.
- The pub.dev homepage, repository and issue tracker links (and the podspec and CONTRIBUTING links) pointed to a GitHub repository that does not exist. They now point to `erykkruk/flutter_fast_image_editor`.

### Changed

- The native filters share one implementation with the chain. Native tests check that the chain matches the filters one by one.

## [1.1.3] - 2026-12-02

### Changed

- Example app: no analyzer warnings on Flutter 3.50, which deprecates `package:flutter/material.dart`. Library code is unchanged, and the minimum SDK stays the same.

## [1.1.2] - 2026-11-03

### Fixed

- **iOS link failure with CocoaPods** (`57 duplicate symbols`). This package
  and its `flutter_bicubic_resize` dependency each exported their own copy of
  stb and a `free_buffer` function. The stb copy is now internal and the
  native function is `image_edit_free_buffer`. No Dart API change.
- **Android build failure on Flutter's current app template.** The plugin
  compiled against SDK 35 while `flutter_bicubic_resize` requires 36.
  `compileSdk` is now 36; `minSdk` is unchanged.

## [1.1.1] - 2026-10-15

### Fixed

- **Out-of-bounds read on malformed EXIF.** A JPEG whose EXIF IFD offset
  was large enough to wrap the computed position negative made the
  orientation parser read memory before the input buffer, which could crash
  the app on a crafted or corrupt photo. The offset is now bounds-checked
  and such files decode as upright.
- **Encoder out-of-memory handling.** A failed buffer grow while encoding the
  output was dereferenced instead of reported; it now returns
  `NativeEditError.allocFailed` without leaking.
- Declared the analyzer excludes Flutter's `AnalysisOptionsMigration`
  requires, in both `analysis_options.yaml` and the example's, so
  `flutter pub get` no longer rewrites them and leaves the tree dirty for
  `pub publish`.

### Changed

- **Faster blur and sharpen at large radii.** The box blur sliding window
  re-summed the whole window for every pixel within `radius` of an edge,
  so cost grew with the radius. It now updates in constant time per pixel
  with byte-identical output (radius 300 on a 2000x1500 image: about 12.8 s
  down to 0.3 s on a desktop build).
- Native regression tests in `test/native/`, run in CI under
  AddressSanitizer and UndefinedBehaviorSanitizer.

## [1.1.0] - 2026-08-24

### Added

- **Operation chains.** `EditOperation` describes an edit as a value rather
  than a call: `BlurOperation`, `SepiaOperation`, `SaturationOperation`,
  `BrightnessOperation`, `ContrastOperation`, `SharpenOperation`,
  `GrayscaleOperation` and `ResizeOperation`. All are `const`, so a preset
  can be a compile-time list, reused across images and sent to an isolate.
- `FastImageEditor.applyAll` runs a chain in order; `applyAllAsync` runs the
  whole chain in one isolate rather than one per step, which would copy the
  image bytes across isolate boundaries between every operation.
- **Batch processing.** `FastImageEditor.applyBatch` applies the same chain
  to a list of images in parallel, with ordered results, a `concurrency` cap
  (defaulting to `defaultBatchConcurrency`, one isolate per core minus one)
  and an `onProgress` callback fired on the calling isolate.

### Changed

- `flutter_lints` raised to `^6.0.0`; the package analyzes clean under the
  stricter rule set.

## [1.0.4] - 2026-06-07

### Added
- `EditRegion.topOnly`, `EditRegion.bottomOnly`, `EditRegion.leftOnly` and
  `EditRegion.rightOnly` const convenience constructors for single-edge
  regions.

## [1.0.3] - 2026-05-13

### Changed
- Replaced the deprecated `library fast_image_editor;` directive with
  the modern unnamed `library;` declaration in the barrel file.

## [1.0.2] - 2026-04-07

### Changed
- Updated installation docs to ^1.0.2

## [1.0.1] - 2026-04-07

### Changed
- Dart SDK constraint: `>=3.2.0 <4.0.0`
- Flutter constraint: `>=3.16.0`
- Android `compileSdk`: 33 → 35
- Android Gradle Plugin: 7.4.2 → 8.7.3
- iOS deployment target: 11.0 → 13.0
- `flutter_bicubic_resize` dependency: ^1.4.0 → ^1.5.0
- Modernized Gradle DSL

## [1.0.0] - 2026-03-13

### Added

- High-quality bicubic image resizing via `flutter_bicubic_resize`
  - `resize` / `resizeAsync` with configurable filter, edge mode, crop
  - Re-exported resize enums: `BicubicFilter`, `EdgeMode`, `CropAnchor`, `CropAspectRatio`
- Radial region effects (`RadialRegion`) — apply filters to circular areas

### Changed

- Promoted to stable 1.0.0 release

## [0.1.0] - 2025-01-01

### Added

- Initial release with 7 image filters:
  - `blur` — Box blur with Gaussian approximation (3 passes)
  - `sepia` — Sepia tone with adjustable intensity
  - `saturation` — Color saturation adjustment
  - `brightness` — Brightness adjustment
  - `contrast` — Contrast adjustment
  - `sharpen` — Unsharp mask sharpening
  - `grayscale` — Luminance-based grayscale conversion
- Region-based effects (apply filter to specific areas of the image)
- Sync and async (Isolate) variants for every filter
- JPEG and PNG support with automatic format detection
- Native C implementation via FFI for maximum performance
- iOS and Android platform support
