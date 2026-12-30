# image-resampler

Quick image resizers can darken fine detail, draw halos around transparent areas and shift the picture by half a pixel. This C++20 library resizes images with box, bilinear, bicubic (Catmull-Rom and Mitchell) and Lanczos3 filters, in linear light, with alpha handling and explicit edge rules.

## Features

- Filters: `Box`, `Bilinear`, `CatmullRom`, `Mitchell`, `Lanczos3`.
- Optional linear light: integer pixels are decoded from sRGB before filtering and encoded back afterwards.
- Alpha: with 2 or 4 channels the last channel is alpha. `Alpha::Straight` colours are multiplied by alpha before filtering, so an invisible pixel does not colour its neighbours; `Alpha::Premultiplied` pixels are filtered as they are.
- Edge modes: `Clamp`, `Mirror` (the edge pixel is not repeated), `Wrap`.
- Pixel types: `std::uint8_t`, `std::uint16_t` and `float`; 1 to 4 channels.
- Typed errors through `ResizeError`.
- A size limit of `max_pixels` = 268435456 for the source, the result and the image between the two passes.

See [docs/SECURITY.md](docs/SECURITY.md) for the threat model and limits.

## Installation

The library is not published in any package registry and has no install step. Add its source to a CMake project, from a checkout with `add_subdirectory` or directly with `FetchContent`:

```cmake
include(FetchContent)
FetchContent_Declare(
  image_resampler
  GIT_REPOSITORY https://github.com/Trysac/u730-image-resampler.git
  GIT_TAG main)
FetchContent_MakeAvailable(image_resampler)
target_link_libraries(your_target PRIVATE trysac::image_resampler)
```

Pin `GIT_TAG` to a commit for builds you want to repeat.

## Usage

The test `the README example runs as written` checks that each non-`#include` line of this block appears in `tests/image_resampler_test.cpp`.

```cpp
#include <trysac/image_resampler/image_resampler.hpp>
namespace ir = trysac::image_resampler;
ir::Image<std::uint8_t> image(2, 2, 4);
for (std::size_t y = 0; y < image.height(); ++y) {
  image.set(y, 0, 0, 255);
  image.set(y, 0, 1, 128);
  image.set(y, 0, 3, 255);
}
const ir::Options options{.linear_light = true, .edge = ir::Edge::Mirror};
const ir::Image<std::uint8_t> resized = ir::resize(image, 100, 100, ir::Filter::Lanczos3, options);
```

## API

- `resize(const ImageView<T>& image, std::size_t new_width, std::size_t new_height, Filter filter, const Options& options = {})` returns an `Image<T>` for `T` equal to `std::uint8_t`, `std::uint16_t` or `float`, with 1 to 4 channels. It throws `ResizeError` on invalid input.
- `ImageView<T>`: non-owning view of rows that may have padding; `data()`, `width()`, `height()`, `channels()`, `stride_bytes()`, `row(y)`, `at(y, x, channel)`.
- `Image<T>`: owning, tightly packed image; adds `set(y, x, channel, value)` and a mutable `data()`. A moved-from image is empty. `at` and `set` throw `std::out_of_range` for an index outside the image.
- `Options`: `linear_light` (`false`), `alpha` (`Alpha::Straight`), `edge` (`Edge::Clamp`).
- `Filter`: `Box`, `Bilinear`, `CatmullRom`, `Mitchell`, `Lanczos3`.
- `Edge`: `Clamp`, `Mirror`, `Wrap`.
- `Alpha`: `Straight`, `Premultiplied`.
- `kernel(Filter filter, double x)`: the value of a filter at a distance.
- `ResizeError`, derived from `std::invalid_argument`; `code()` is one of `ZeroSize`, `StrideTooSmall`, `StrideMisaligned`, `TooManyPixels`, `UnsupportedChannels`, `InvalidImage`.

Rules worth knowing:

- Alpha exists only with 2 or 4 channels, as the last one. It is never treated as sRGB, and a fully transparent result has colour 0.
- `float` pixels are taken as linear already: `linear_light` has no effect on them and values above 1 are kept.
- At the same size every filter returns equal pixels, except `Mitchell`, which blurs by design.
- Shrinking widens the filter by the scale factor; weights are normalized to a sum of 1. Pixel centres are at `x + 0.5`.
- `max_pixels` = 268435456 applies to the source, the result and the image between the two passes.

## How to verify

You need CMake 3.29 or later, Ninja, clang 23 and vcpkg. From the root of a checkout:

```bash
cmake -P scripts/configure.cmake
cmake -P scripts/check.cmake
```

The second command runs the format, lint, test, coverage and documentation checks.

## Performance

This README quotes no timings. The test `timing comparison` prints how long `resize` and the direct 2D sum of the test suite take for the same image on your machine; no test asserts a time.

## License

MIT
