# Architecture

## Overview

`resize` runs two one-dimensional passes, one over the rows and one over the columns, with weights computed once per output column and row. The passes work on `float` values between decoding and encoding.

1. Validate the view, the target size and the size of the image between the passes.
2. Decode: scale integers to 0..1, convert sRGB to linear light if requested, multiply straight colours by alpha.
3. Run the pass order whose intermediate image is smaller.
4. Encode: divide straight colours by the filtered alpha, convert back to sRGB, round and limit integers, and keep `float` values unclamped.

## Rules

- **Weights** of an output pixel are normalized to a sum of 1. When an image shrinks, the filter is widened by the scale factor. Distances are integer fractions, so the border of the box filter does not depend on rounding. At most 2^20 weights (16 MiB) are kept in memory; a wider window is computed again for each pixel, which is slower but does not use more memory.
- **Edges**: an index outside the image is resolved by `Edge` before the pixel is read. `Mirror` does not repeat the edge pixel.
- **Alpha** exists only with 2 or 4 channels, as the last one. It is never converted from sRGB. A fully transparent result has colour 0.
- **Linear light** applies to integer types only. `float` pixels are taken as linear and are not limited to 0..1.
- **Same size**: the pixels are copied for every filter that is an identity there, which is all except `Mitchell`.
- **Errors**: every invalid argument throws `ResizeError` with a code.

## Structure

- `include/trysac/image_resampler/image_resampler.hpp`: the whole library; `detail` is not public API.
- `src/image_resampler.cpp`: includes the header, so the library has one compiled file.
- `tests/image_resampler_test.cpp`: the Catch2 tests and the direct 2D reference they compare with.
