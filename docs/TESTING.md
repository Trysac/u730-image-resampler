# Testing

Run all checks with:

```bash
cmake -P scripts/check.cmake
```

Run only tests:

```bash
cmake -P scripts/check.cmake -- tests
```

Test coverage is measured with llvm-cov; the gate requires at least 80% line coverage.

## What the tests cover

The tests are in `tests/image_resampler_test.cpp` and use Catch2. The file also contains `naive_resize`, a direct 2D sum in double precision with its own kernels, edge handling and colour conversion, and helpers that build random images and compare results.

- **Kernel values** (`kernel values are the known ones`): known values of all five filters at selected distances.
- **Result shape** (`resize returns an image of the same type and the new size`): output type, dimensions, channels and stride.
- **Normalized weights** (`the weights of each output pixel add up to 1`): weights sum to 1 within `1e-6` for all filters and edge modes on several source sizes.
- **Constant colour** (`an image of one colour keeps that colour exactly`): a uniform image stays uniform for all filters, with and without linear light.
- **Shrinking** (`a reduced chequerboard is even grey`): a 64x64 chequerboard reduced to 8x8 with `Edge::Wrap` gives an even grey.
- **Mirroring** (`a mirrored image gives the mirror of the result`): pixel centres are at `x + 0.5`, so mirroring the input mirrors the output.
- **Edge modes** (`each edge mode reads its own neighbours of a 4x1 image`): `Clamp`, `Mirror` and `Wrap` on a 4x1 image, plus `detail::apply_edge`.
- **Linear light** (`black and white in equal parts give 188 in linear light and 128 without it`, `linear light does not change alpha`): sRGB decoding/encoding and alpha preservation.
- **Alpha** (`an invisible red pixel does not colour its neighbours`, `a fully transparent result has no colour`, `the third channel of an RGB image is a colour, not alpha`): straight versus premultiplied alpha and channel interpretation.
- **Same size** (`the same size returns equal pixels`, `Mitchell blurs an image of the same size`): identity for `Box`, `Bilinear`, `CatmullRom`, `Lanczos3`, and blur for `Mitchell`.
- **Errors** (`invalid input throws ResizeError with its code`, `pixel access outside the image throws`): zero sizes, bad strides, too many pixels, unsupported channels, invalid pointers and out-of-range access.
- **Ownership and layout** (`a moved-from image is empty`, `the padding at the end of each row is not read as pixels`): moved-from state and row padding.
- **Float pixels** (`float pixels are not clamped and ignore linear_light`): values outside 0..1 are kept and `linear_light` has no effect.
- **Intermediate size** (`a column becomes a row through the small intermediate`): the pass order chooses the smaller intermediate image.
- **Reference comparison** (`the two-pass result equals naive_resize within one level`): 200 fixed-seed random rounds per pixel type, comparing `resize` with `naive_resize`; integer results may differ by one level and `float` results by `1e-4`. Straight colours are compared where the result is at least 1/16 opaque.
- **Timing** (`timing comparison`): prints the time of `resize` and `naive_resize`; no time is asserted.
- **README** (`the README example runs as written`): runs the example and checks that each non-`#include` line of the README's first C++ block appears in the test file.

Random seeds are fixed. No test uses the network. Images near `max_pixels` are not resized in the tests.
