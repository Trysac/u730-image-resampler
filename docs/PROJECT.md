# Project

## Purpose

Provide a C++20 image resizing library with box, bilinear, bicubic (Catmull-Rom and Mitchell) and Lanczos3 filters, linear-light processing for integer pixels, alpha handling and exact edge rules. The library addresses the darkening of fine detail, halos around transparent areas and half-pixel shifts produced by simple resizers.

## Scope

- Resizing images with 1 to 4 channels for `std::uint8_t`, `std::uint16_t` and `float` pixel types.
- Filters: `Box`, `Bilinear`, `CatmullRom`, `Mitchell`, `Lanczos3`.
- Edge modes: `Clamp`, `Mirror`, `Wrap`.
- Alpha modes: `Straight`, `Premultiplied`.
- Linear-light processing through sRGB decoding and encoding for integer pixel types.
- Two-pass separable resampling with normalized weights; pixel centres at `x + 0.5`.
- Typed errors through `ResizeError` and a `max_pixels` limit.

Out of scope: image file I/O, SIMD optimizations, GPU acceleration and neural enhancement.

## License

MIT
