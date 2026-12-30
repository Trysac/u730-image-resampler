# Security

**Defended:** The library may receive image sizes, strides and pixels from untrusted callers. Before it reads a pixel it checks that:

- the width, height and target size are not zero, and there are 1 to 4 channels;
- the source, the result and the image between the two passes have at most `max_pixels` pixels, with checked multiplications that cannot overflow;
- the stride holds a whole row, is a multiple of the pixel type's alignment, and the last row is addressable;
- the data pointer is not null.

Each failure throws `ResizeError` with a code from `ResizeError::Code`. Error messages do not contain pixel data, and the library writes no logs. Pixel access through `at` and `set` outside the image throws `std::out_of_range`.

**Not defended:** An `ImageView` cannot know how long the caller's buffer is. The caller must ensure that it holds `height` rows of `stride_bytes`, and that the data pointer remains valid for the call. The library does no file I/O and uses no network. It does not validate pixel values: `float` pixels are not clamped and may be any value.

## Limits

`max_pixels` is 268435456. It bounds the number of pixels in the source, the result and the intermediate image, not time: an image near the limit with four channels needs several gigabytes. Callers that accept images from others should set a lower limit of their own.
