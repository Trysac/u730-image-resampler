/// @file
/// @brief Image resampling: resize images with box, bilinear, bicubic and Lanczos filters.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace trysac::image_resampler {

/// @brief Maximum number of pixels in an image (width * height).
constexpr std::size_t max_pixels = 268435456;  // 256 megapixels

/// @brief The supported pixel types.
/// @tparam T The type of one stored channel value.
template <typename T>
concept Pixel = std::same_as<T, std::uint8_t> || std::same_as<T, std::uint16_t> || std::same_as<T, float>;

/// @brief Interpolation filters.
enum class Filter : std::uint8_t {
  Box,         ///< Box filter: nearest area.
  Bilinear,    ///< Triangle filter.
  CatmullRom,  ///< Bicubic with B = 0, C = 0.5.
  Mitchell,    ///< Bicubic with B = C = 1/3.
  Lanczos3,    ///< Windowed sinc with support 3.
};

/// @brief Edge handling modes for out-of-bounds sampling.
enum class Edge : std::uint8_t {
  Clamp,   ///< Repeat the edge pixel.
  Mirror,  ///< Reflect without repeating the edge pixel.
  Wrap,    ///< Wrap around periodically.
};

/// @brief Alpha interpretation of images with 2 or 4 channels, whose last channel is alpha.
///
/// Images with 1 or 3 channels have no alpha, so this option does not change them.
enum class Alpha : std::uint8_t {
  Straight,       ///< Colour is not premultiplied by alpha.
  Premultiplied,  ///< Colour is already multiplied by alpha.
};

/// @brief Options for resizing.
struct Options {
  bool linear_light = false;      ///< Filter in linear light (integer pixel types only).
  Alpha alpha = Alpha::Straight;  ///< Alpha interpretation of the input.
  Edge edge = Edge::Clamp;        ///< Edge handling for out-of-bounds samples.
};

/// @brief Base error class for all resizing errors.
class ResizeError : public std::invalid_argument {
 public:
  /// @brief Machine-readable error codes.
  enum class Code : std::uint8_t {
    ZeroSize,             ///< Width or height is zero.
    StrideTooSmall,       ///< Stride in bytes is smaller than width * channels * sizeof(T).
    StrideMisaligned,     ///< Stride in bytes is not a multiple of the size of a channel value.
    TooManyPixels,        ///< width * height exceeds max_pixels.
    UnsupportedChannels,  ///< Number of channels is not 1 to 4.
    InvalidImage,         ///< Data pointer is null, or the rows cannot fit in memory.
  };

  /// @brief Creates a ResizeError.
  /// @param code The error code.
  /// @param message Human-readable description (never contains secrets or large input).
  ResizeError(Code code, const std::string& message) : std::invalid_argument(message), code_(code) {}

  /// @brief Returns the machine-readable error code.
  /// @return The code.
  [[nodiscard]] Code code() const noexcept { return code_; }

 private:
  Code code_;
};

namespace detail {

/// @brief Checks the shape of an image and returns the length of a row without padding.
/// @tparam T Pixel type.
/// @param width Width in pixels.
/// @param height Height in pixels.
/// @param channels Number of channels.
/// @return Bytes in a tightly packed row.
/// @throws ResizeError on a zero size, an unsupported channel count or more than max_pixels pixels.
template <Pixel T>
[[nodiscard]] std::size_t packed_stride(std::size_t width, std::size_t height, std::size_t channels) {
  if (width == 0 || height == 0) {
    throw ResizeError(ResizeError::Code::ZeroSize, "width and height must be positive");
  }
  if (channels == 0 || channels > 4) {
    throw ResizeError(ResizeError::Code::UnsupportedChannels, "channels must be 1 to 4");
  }
  // Dividing cannot overflow; the product width * height can.
  if (width > max_pixels / height) {
    throw ResizeError(ResizeError::Code::TooManyPixels, "the image has more than max_pixels pixels");
  }
  return width * channels * sizeof(T);
}

/// @brief Returns a pointer to an object of type T located at a byte offset from a base pointer.
/// @tparam T Element type.
/// @param base Pointer to the start of the buffer.
/// @param byte_offset Offset in bytes from base.
/// @return Pointer to the object at byte_offset.
template <typename T>
[[nodiscard]] inline const T* element_at(const T* base, std::size_t byte_offset) noexcept {
  const void* base_void = base;
  const auto* bytes = static_cast<const std::byte*>(base_void);
  const std::span<const std::byte> region(bytes, byte_offset + sizeof(T));
  const void* target = region.subspan(byte_offset).data();
  return static_cast<const T*>(target);
}

}  // namespace detail

/// @brief Non-owning view over image data.
/// @tparam T Pixel type (std::uint8_t, std::uint16_t or float).
template <Pixel T>
class ImageView {
 public:
  /// @brief Constructs an empty view, which resize() rejects.
  ImageView() = default;

  /// @brief Constructs a view.
  /// @param data Pointer to the first pixel.
  /// @param width Width in pixels.
  /// @param height Height in pixels.
  /// @param channels Number of channels (1-4).
  /// @param stride_bytes Stride in bytes between consecutive rows.
  ImageView(const T* data, std::size_t width, std::size_t height, std::size_t channels, std::size_t stride_bytes)
      : data_(data), width_(width), height_(height), channels_(channels), stride_bytes_(stride_bytes) {}

  /// @brief Returns a pointer to the first pixel of a row.
  /// @param y Row index (0 <= y < height).
  /// @return Pointer to the row start.
  [[nodiscard]] const T* row(std::size_t y) const noexcept { return detail::element_at(data_, y * stride_bytes_); }

  /// @brief Raw data pointer.
  /// @return Pointer to the first pixel.
  [[nodiscard]] const T* data() const noexcept { return data_; }

  /// @brief Image width.
  /// @return Width in pixels.
  [[nodiscard]] std::size_t width() const noexcept { return width_; }

  /// @brief Image height.
  /// @return Height in pixels.
  [[nodiscard]] std::size_t height() const noexcept { return height_; }

  /// @brief Number of channels.
  /// @return The channel count.
  [[nodiscard]] std::size_t channels() const noexcept { return channels_; }

  /// @brief Stride in bytes.
  /// @return Bytes between consecutive rows.
  [[nodiscard]] std::size_t stride_bytes() const noexcept { return stride_bytes_; }

  /// @brief Reads one channel of one pixel, checking bounds.
  /// @param y Row index.
  /// @param x Column index.
  /// @param channel Channel index.
  /// @return The channel value.
  /// @throws std::out_of_range if y, x or channel is out of range.
  [[nodiscard]] T at(std::size_t y, std::size_t x, std::size_t channel) const {
    if (y >= height_ || x >= width_ || channel >= channels_) {
      throw std::out_of_range("pixel index out of range");
    }
    const std::size_t offset = ((x * channels_) + channel) * sizeof(T);
    return *detail::element_at(row(y), offset);
  }

 protected:
  /// @brief Replaces the data pointer.
  /// @param data The new data pointer.
  void set_data(const T* data) noexcept { data_ = data; }

 private:
  const T* data_ = nullptr;
  std::size_t width_ = 0;
  std::size_t height_ = 0;
  std::size_t channels_ = 0;
  std::size_t stride_bytes_ = 0;
};

/// @brief Owning image container.
/// @tparam T Pixel type.
template <Pixel T>
class Image : public ImageView<T> {
 public:
  /// @brief Allocates an image with tightly packed rows (stride = width * channels * sizeof(T)).
  /// @param width Width in pixels.
  /// @param height Height in pixels.
  /// @param channels Number of channels (1-4).
  /// @throws ResizeError on a zero size, an unsupported channel count or more than max_pixels pixels.
  Image(std::size_t width, std::size_t height, std::size_t channels)
      : ImageView<T>(nullptr, width, height, channels, detail::packed_stride<T>(width, height, channels)),
        buffer_(width * height * channels) {
    this->set_data(buffer_.data());
  }

  /// @brief Copying is not allowed: an image owns its pixels.
  Image(const Image&) = delete;

  /// @brief Copy assignment is not allowed.
  /// @return Nothing; deleted.
  Image& operator=(const Image&) = delete;

  /// @brief Move constructor.
  /// @param other The image to take the pixels from; it is left empty, with a size of zero.
  Image(Image&& other) noexcept
      : ImageView<T>(std::exchange(static_cast<ImageView<T>&>(other), ImageView<T>())),
        buffer_(std::move(other.buffer_)) {}

  /// @brief Move assignment.
  /// @param other The image to take the pixels from; it is left empty, with a size of zero.
  /// @return This image.
  Image& operator=(Image&& other) noexcept {
    if (this != &other) {
      ImageView<T>::operator=(std::exchange(static_cast<ImageView<T>&>(other), ImageView<T>()));
      buffer_ = std::move(other.buffer_);
    }
    return *this;
  }

  /// @brief Destroys the image.
  ~Image() = default;

  /// @brief Mutable data pointer (use to fill pixels before resizing).
  /// @return Pointer to the first pixel.
  [[nodiscard]] T* data() noexcept { return buffer_.data(); }

  /// @brief Const data pointer.
  /// @return Pointer to the first pixel.
  [[nodiscard]] const T* data() const noexcept { return buffer_.data(); }

  /// @brief Writes one channel of one pixel, checking bounds.
  /// @param y Row index.
  /// @param x Column index.
  /// @param channel Channel index.
  /// @param value The value to store.
  /// @throws std::out_of_range if y, x or channel is out of range.
  void set(std::size_t y, std::size_t x, std::size_t channel, T value) {
    const std::size_t width = this->width();
    const std::size_t height = this->height();
    const std::size_t channels = this->channels();
    if (y >= height || x >= width || channel >= channels) {
      throw std::out_of_range("pixel index out of range");
    }
    buffer_.at((((y * width) + x) * channels) + channel) = value;
  }

 private:
  std::vector<T> buffer_;
};

/// @brief Computes the raw kernel value for a given filter at distance x from the center.
/// @param filter The filter.
/// @param x Distance from center (in units of input pixels).
/// @return The kernel value.
/// @throws std::invalid_argument if filter is unknown.
[[nodiscard]] inline double kernel(Filter filter, double x) {
  const double ax = std::abs(x);
  switch (filter) {
    case Filter::Box:
      return (ax <= 0.5) ? 1.0 : 0.0;
    case Filter::Bilinear:
      return (ax <= 1.0) ? (1.0 - ax) : 0.0;
    case Filter::CatmullRom: {
      if (ax < 1.0) {
        const double p = (1.5 * ax) - 2.5;
        return ((p * ax * ax) + 1.0);
      }
      if (ax < 2.0) {
        const double p = (-0.5 * ax) + 2.5;
        const double q = (p * ax) - 4.0;
        return ((q * ax) + 2.0);
      }
      return 0.0;
    }
    case Filter::Mitchell: {
      if (ax < 1.0) {
        const double p = ((7.0 / 6.0) * ax) - 2.0;
        return ((p * ax * ax) + (8.0 / 9.0));
      }
      if (ax < 2.0) {
        const double p = ((-7.0 / 18.0) * ax) + 2.0;
        const double q = (p * ax) - (10.0 / 3.0);
        return ((q * ax) + (16.0 / 9.0));
      }
      return 0.0;
    }
    case Filter::Lanczos3: {
      if (ax >= 3.0) {
        return 0.0;
      }
      if (ax < 1e-12) {
        return 1.0;
      }
      const double pi_x = std::numbers::pi * ax;
      return (std::sin(pi_x) / pi_x) * (std::sin(pi_x / 3.0) / (pi_x / 3.0));
    }
    default:
      throw std::invalid_argument("unknown filter");
  }
}

namespace detail {

/// @brief Support radius (half-width) of each filter in input pixels.
/// @param filter The filter.
/// @return The support radius.
[[nodiscard]] inline double kernel_support(Filter filter) {
  switch (filter) {
    case Filter::Box:
      return 0.5;
    case Filter::Bilinear:
      return 1.0;
    case Filter::CatmullRom:
    case Filter::Mitchell:
      return 2.0;
    case Filter::Lanczos3:
      return 3.0;
    default:
      return 0.0;
  }
}

/// @brief Applies edge handling to a source index.
/// @param i Requested index (may be out of range).
/// @param len Length of the dimension.
/// @param edge Edge handling mode.
/// @return An index in [0, len).
[[nodiscard]] inline std::size_t apply_edge(std::int64_t i, std::size_t len, Edge edge) {
  const auto n = static_cast<std::int64_t>(len);
  if (n <= 0) {
    return 0;
  }
  switch (edge) {
    case Edge::Clamp: {
      if (i < 0) {
        return 0;
      }
      if (i >= n) {
        return static_cast<std::size_t>(n - 1);
      }
      return static_cast<std::size_t>(i);
    }
    case Edge::Mirror: {
      if (n == 1) {
        return 0;
      }
      const auto period = (2 * n) - 2;
      auto idx = i % period;
      if (idx < 0) {
        idx += period;
      }
      if (idx >= n) {
        idx = period - idx;
      }
      return static_cast<std::size_t>(idx);
    }
    case Edge::Wrap: {
      auto idx = i % n;
      if (idx < 0) {
        idx += n;
      }
      return static_cast<std::size_t>(idx);
    }
    default:
      return 0;
  }
}

/// @brief Converts an sRGB-encoded value in [0,1] to linear light.
/// @param value Encoded value.
/// @return Linear value.
[[nodiscard]] inline double srgb_to_linear(double value) {
  if (value <= 0.04045) {
    return value / 12.92;
  }
  return std::pow((value + 0.055) / 1.055, 2.4);
}

/// @brief Converts a linear-light value in [0,1] to sRGB encoding.
/// @param value Linear value.
/// @return Encoded value.
[[nodiscard]] inline double linear_to_srgb(double value) {
  if (value <= 0.0031308) {
    return 12.92 * value;
  }
  return (1.055 * std::pow(value, 1.0 / 2.4)) - 0.055;
}

/// @brief Returns how many channels hold colour: images with 2 or 4 channels end with alpha.
/// @param channels Number of channels.
/// @return The number of colour channels.
[[nodiscard]] inline std::size_t colour_channels(std::size_t channels) noexcept {
  return (channels == 2 || channels == 4) ? channels - 1 : channels;
}

/// @brief Tells whether the pixels are converted to linear light: float pixels never are.
/// @tparam T Pixel type.
/// @param options The options of the resize.
/// @return True when sRGB values must be decoded and encoded.
template <Pixel T>
[[nodiscard]] bool uses_linear_light(const Options& options) noexcept {
  return std::integral<T> && options.linear_light;
}

/// @brief Converts a stored value to a number, with the integer range mapped to [0,1].
/// @tparam T Pixel type.
/// @param value Stored value.
/// @return The number.
template <Pixel T>
[[nodiscard]] double normalize(T value) noexcept {
  if constexpr (std::integral<T>) {
    return static_cast<double>(value) / static_cast<double>(std::numeric_limits<T>::max());
  } else {
    return static_cast<double>(value);
  }
}

/// @brief Converts a number to a stored value; integers are clamped and rounded, float is kept as it is.
/// @tparam T Pixel type.
/// @param value The number.
/// @return The stored value.
template <Pixel T>
[[nodiscard]] T quantize(double value) {
  if constexpr (std::integral<T>) {
    return static_cast<T>(
        std::lround(std::clamp(value, 0.0, 1.0) * static_cast<double>(std::numeric_limits<T>::max())));
  } else {
    return static_cast<T>(value);
  }
}

/// @brief Converts a colour value to the value that is filtered: linear if asked, and multiplied by alpha.
/// @param value Normalized colour value.
/// @param alpha Alpha of the pixel, or 1 without an alpha channel.
/// @param mode Whether the colour is already multiplied by alpha.
/// @param linear Whether to decode sRGB.
/// @return The value to filter.
[[nodiscard]] inline double decode_colour(double value, double alpha, Alpha mode, bool linear) {
  if (mode == Alpha::Straight) {
    return (linear ? srgb_to_linear(value) : value) * alpha;
  }
  if (!linear) {
    return value;
  }
  // The sRGB curve applies to the colour itself, so alpha is divided out first.
  return (alpha > 0.0) ? srgb_to_linear(std::min(value / alpha, 1.0)) * alpha : 0.0;
}

/// @brief Reverses decode_colour() after filtering.
/// @param value Filtered value, multiplied by alpha.
/// @param alpha Filtered alpha, or 1 without an alpha channel.
/// @param mode Whether the result stays multiplied by alpha.
/// @param linear Whether to encode sRGB.
/// @return The normalized colour value; 0 when a straight colour has no alpha left.
[[nodiscard]] inline double encode_colour(double value, double alpha, Alpha mode, bool linear) {
  if (mode == Alpha::Premultiplied && !linear) {
    return (alpha > 0.0) ? value : 0.0;
  }
  const double colour = (alpha > 0.0) ? value / alpha : 0.0;
  if (!linear) {
    return colour;
  }
  const double encoded = linear_to_srgb(std::clamp(colour, 0.0, 1.0));
  return (mode == Alpha::Premultiplied) ? encoded * std::clamp(alpha, 0.0, 1.0) : encoded;
}

/// @brief One source sample and its normalized weight.
struct Tap {
  std::size_t index = 0;  ///< Source index after edge handling.
  double weight = 0.0;    ///< Normalized weight.
};

/// @brief Decoded pixels, tightly packed.
struct Grid {
  std::size_t width = 0;      ///< Width in pixels.
  std::size_t height = 0;     ///< Height in pixels.
  std::size_t channels = 0;   ///< Number of channels.
  std::vector<float> values;  ///< Row by row, width * height * channels values.
};

/// @brief Allocates a grid of zeros.
/// @param width Width in pixels.
/// @param height Height in pixels.
/// @param channels Number of channels.
/// @return The grid.
[[nodiscard]] inline Grid make_grid(std::size_t width, std::size_t height, std::size_t channels) {
  return Grid{
      .width = width,
      .height = height,
      .channels = channels,
      .values = std::vector<float>(width * height * channels, 0.0F),
  };
}

/// @brief Decodes an image into the values that are filtered.
/// @tparam T Pixel type.
/// @param image The image.
/// @param options The options of the resize.
/// @return The decoded pixels.
template <Pixel T>
[[nodiscard]] Grid decode(const ImageView<T>& image, const Options& options) {
  Grid grid = make_grid(image.width(), image.height(), image.channels());
  const std::size_t colours = colour_channels(image.channels());
  const bool linear = uses_linear_light<T>(options);
  std::size_t out = 0;
  for (std::size_t y = 0; y < image.height(); ++y) {
    for (std::size_t x = 0; x < image.width(); ++x) {
      const double alpha = (colours < image.channels()) ? normalize(image.at(y, x, colours)) : 1.0;
      for (std::size_t channel = 0; channel < image.channels(); ++channel) {
        const double value = normalize(image.at(y, x, channel));
        grid.values.at(out) =
            static_cast<float>((channel < colours) ? decode_colour(value, alpha, options.alpha, linear) : value);
        ++out;
      }
    }
  }
  return grid;
}

/// @brief Encodes filtered values as an image.
/// @tparam T Pixel type.
/// @param grid The filtered values.
/// @param options The options of the resize.
/// @return The image.
template <Pixel T>
[[nodiscard]] Image<T> encode(const Grid& grid, const Options& options) {
  Image<T> image(grid.width, grid.height, grid.channels);
  const std::size_t colours = colour_channels(grid.channels);
  const bool linear = uses_linear_light<T>(options);
  std::size_t base = 0;
  for (std::size_t y = 0; y < grid.height; ++y) {
    for (std::size_t x = 0; x < grid.width; ++x) {
      const double alpha = (colours < grid.channels) ? static_cast<double>(grid.values.at(base + colours)) : 1.0;
      const bool transparent_premultiplied =
          options.alpha == Alpha::Premultiplied && !linear && std::integral<T> && quantize<T>(alpha) == T{};
      for (std::size_t channel = 0; channel < grid.channels; ++channel) {
        const auto value = static_cast<double>(grid.values.at(base + channel));
        double stored = (channel < colours) ? encode_colour(value, alpha, options.alpha, linear) : value;
        if (transparent_premultiplied && channel < colours) {
          stored = 0.0;
        }
        image.set(y, x, channel, quantize<T>(stored));
      }
      base += grid.channels;
    }
  }
  return image;
}

/// @brief The virtual sample window of one output position along one axis.
struct Window {
  std::int64_t first = 0;       ///< First virtual sample index.
  std::int64_t last = -1;       ///< Last virtual sample index.
  std::int64_t origin = 0;      ///< Numerator of the output centre.
  std::int64_t target = 1;      ///< Length of the destination dimension.
  std::int64_t widest = 1;      ///< Wider of the source and destination dimensions.
  Filter filter = Filter::Box;  ///< Filter to evaluate.

  /// @brief Raw (unnormalized) kernel weight of a virtual sample.
  /// @param i Virtual sample index.
  /// @return The weight.
  [[nodiscard]] double weight(std::int64_t i) const {
    const double distance = static_cast<double>((2 * target * i) - origin) / static_cast<double>(2 * widest);
    return kernel(filter, distance);
  }

  /// @brief Number of virtual samples in the window.
  /// @return last - first + 1.
  [[nodiscard]] std::size_t count() const { return static_cast<std::size_t>((last - first) + 1); }

  /// @brief Sum of the raw weights of the window.
  /// @return The sum.
  [[nodiscard]] double total() const {
    double sum = 0.0;
    for (std::int64_t i = first; i <= last; ++i) {
      sum += weight(i);
    }
    return sum;
  }
};

/// @brief Builds the virtual sample window of one output position along one axis.
///
/// Distances are kept as integer fractions until the last division, so a sample that lies exactly on the border of the
/// box filter is on the border for the mirrored image too. Lengths up to max_pixels cannot overflow.
/// @param out_index Output position.
/// @param src_len Length of the source dimension.
/// @param dst_len Length of the destination dimension.
/// @param filter Filter to use.
/// @return The window.
[[nodiscard]] inline Window make_window(std::size_t out_index, std::size_t src_len, std::size_t dst_len,
                                        Filter filter) {
  const auto source = static_cast<std::int64_t>(src_len);
  const auto target = static_cast<std::int64_t>(dst_len);
  // Pixel centres are at x + 0.5: centre = (out_index + 0.5) * source / target - 0.5 = origin / (2 * target).
  const std::int64_t origin = (((2 * static_cast<std::int64_t>(out_index)) + 1) * source) - target;
  const double centre = static_cast<double>(origin) / static_cast<double>(2 * target);
  // Reducing widens the kernel by source / target.
  const std::int64_t widest = std::max(source, target);
  const double support = kernel_support(filter) * static_cast<double>(widest) / static_cast<double>(target);
  return Window{
      .first = static_cast<std::int64_t>(std::floor(centre - support)),
      .last = static_cast<std::int64_t>(std::ceil(centre + support)),
      .origin = origin,
      .target = target,
      .widest = widest,
      .filter = filter,
  };
}

/// @brief Most taps kept in memory at the same time (16 MiB); a wider window is walked again for each pixel.
inline constexpr std::size_t max_cached_taps = std::size_t{1} << 20U;

/// @brief Visits the taps of one output position in order, without storing them.
/// @tparam Visit Callable that takes a Tap.
/// @param window The window of the output position.
/// @param total Sum of the raw weights of the window.
/// @param length Length of the source dimension.
/// @param edge Edge handling mode.
/// @param visit Called with each tap whose weight is not 0.
template <typename Visit>
void for_each_tap(const Window& window, double total, std::size_t length, Edge edge, const Visit& visit) {
  for (std::int64_t i = window.first; i <= window.last; ++i) {
    const double weight = window.weight(i);
    if (weight != 0.0) {
      visit(Tap{.index = apply_edge(i, length, edge), .weight = weight / total});
    }
  }
}

/// @brief Lists the taps of one output position.
/// @param window The window of the output position.
/// @param length Length of the source dimension.
/// @param edge Edge handling mode.
/// @return The taps, normalized so that the weights sum to 1.
[[nodiscard]] inline std::vector<Tap> make_taps(const Window& window, std::size_t length, Edge edge) {
  std::vector<Tap> taps;
  taps.reserve(window.count());
  for_each_tap(window, window.total(), length, edge, [&taps](const Tap& tap) { taps.push_back(tap); });
  return taps;
}

/// @brief Resamples every row to a new width.
/// @param source The pixels.
/// @param width The new width.
/// @param filter Filter to use.
/// @param edge Edge handling mode.
/// @return The resampled pixels, with the height of the source.
[[nodiscard]] inline Grid convolve_rows(const Grid& source, std::size_t width, Filter filter, Edge edge) {
  struct Column {
    Window window;
    double total = 0.0;
    std::vector<Tap> taps;
  };
  // The windows of one pass differ by two samples at most.
  const std::size_t widest = make_window(0, source.width, width, filter).count() + 2;
  const bool cached = widest <= max_cached_taps;
  const std::size_t block = cached ? std::clamp<std::size_t>(max_cached_taps / widest, 1, 256) : 256;
  Grid result = make_grid(width, source.height, source.channels);
  std::vector<Column> columns;
  for (std::size_t first = 0; first < width; first += block) {
    const std::size_t count = std::min(block, width - first);
    columns.clear();
    columns.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
      const Window window = make_window(first + i, source.width, width, filter);
      columns.push_back(Column{
          .window = window,
          .total = cached ? 1.0 : window.total(),
          .taps = cached ? make_taps(window, source.width, edge) : std::vector<Tap>(),
      });
    }
    for (std::size_t y = 0; y < source.height; ++y) {
      std::size_t out = ((y * width) + first) * source.channels;
      for (const Column& column : columns) {
        std::array<double, 4> sums{};
        const auto add = [&sums, &source, y](const Tap& tap) {
          const std::size_t in = ((y * source.width) + tap.index) * source.channels;
          for (std::size_t channel = 0; channel < source.channels; ++channel) {
            sums.at(channel) += tap.weight * static_cast<double>(source.values.at(in + channel));
          }
        };
        if (cached) {
          std::ranges::for_each(column.taps, add);
        } else {
          for_each_tap(column.window, column.total, source.width, edge, add);
        }
        for (std::size_t channel = 0; channel < source.channels; ++channel) {
          result.values.at(out + channel) = static_cast<float>(sums.at(channel));
        }
        out += source.channels;
      }
    }
  }
  return result;
}

/// @brief Resamples every column to a new height.
/// @param source The pixels.
/// @param height The new height.
/// @param filter Filter to use.
/// @param edge Edge handling mode.
/// @return The resampled pixels, with the width of the source.
[[nodiscard]] inline Grid convolve_columns(const Grid& source, std::size_t height, Filter filter, Edge edge) {
  constexpr std::size_t block = 1024;
  Grid result = make_grid(source.width, height, source.channels);
  const std::size_t row_length = source.width * source.channels;
  std::array<double, block> sums{};
  for (std::size_t y = 0; y < height; ++y) {
    const Window window = make_window(y, source.height, height, filter);
    const bool cached = window.count() <= max_cached_taps;
    const std::vector<Tap> taps = cached ? make_taps(window, source.height, edge) : std::vector<Tap>();
    const double total = cached ? 1.0 : window.total();
    for (std::size_t first = 0; first < row_length; first += block) {
      const std::size_t count = std::min(block, row_length - first);
      sums.fill(0.0);
      const auto add = [&sums, &source, row_length, first, count](const Tap& tap) {
        const std::size_t in = (tap.index * row_length) + first;
        for (std::size_t i = 0; i < count; ++i) {
          sums.at(i) += tap.weight * static_cast<double>(source.values.at(in + i));
        }
      };
      if (cached) {
        std::ranges::for_each(taps, add);
      } else {
        for_each_tap(window, total, source.height, edge, add);
      }
      for (std::size_t i = 0; i < count; ++i) {
        result.values.at((y * row_length) + first + i) = static_cast<float>(sums.at(i));
      }
    }
  }
  return result;
}

}  // namespace detail

/// @brief Resizes an image using separable two-pass filtering.
///
/// The same size returns the same pixels, except with Filter::Mitchell, which blurs by definition. When the size
/// changes, fully transparent pixels of a straight-alpha image get the colour 0.
/// @tparam T Pixel type (std::uint8_t, std::uint16_t or float).
/// @param image Input image.
/// @param new_width New width in pixels.
/// @param new_height New height in pixels.
/// @param filter Filter to use.
/// @param options Options (edge, alpha, linear_light).
/// @return The resized image (tightly packed).
/// @throws ResizeError on a zero size, an unsupported channel count, too many pixels, a short or misaligned stride,
/// null data or rows that cannot fit in memory.
template <Pixel T>
[[nodiscard]] Image<T> resize(const ImageView<T>& image, std::size_t new_width, std::size_t new_height, Filter filter,
                              const Options& options = {}) {
  if (image.stride_bytes() < detail::packed_stride<T>(image.width(), image.height(), image.channels())) {
    throw ResizeError(ResizeError::Code::StrideTooSmall, "stride is smaller than width * channels * sizeof(T)");
  }
  if (image.stride_bytes() % sizeof(T) != 0) {
    throw ResizeError(ResizeError::Code::StrideMisaligned, "stride is not a multiple of sizeof(T)");
  }
  if (image.data() == nullptr) {
    throw ResizeError(ResizeError::Code::InvalidImage, "data pointer is null");
  }
  if (image.stride_bytes() > std::numeric_limits<std::size_t>::max() / image.height()) {
    throw ResizeError(ResizeError::Code::InvalidImage, "the rows cannot fit in memory");
  }

  Image<T> output(new_width, new_height, image.channels());
  if (new_width == image.width() && new_height == image.height() && filter != Filter::Mitchell) {
    for (std::size_t y = 0; y < new_height; ++y) {
      for (std::size_t x = 0; x < new_width; ++x) {
        for (std::size_t channel = 0; channel < image.channels(); ++channel) {
          output.set(y, x, channel, image.at(y, x, channel));
        }
      }
    }
    return output;
  }

  const detail::Grid source = detail::decode(image, options);
  // Both orders give the same result. The smaller intermediate never has more than max_pixels pixels, because the
  // product of the two intermediates equals the product of the input and output pixel counts.
  const std::uint64_t rows_first = std::uint64_t{new_width} * image.height();
  const std::uint64_t columns_first = std::uint64_t{image.width()} * new_height;
  const detail::Grid result =
      (rows_first <= columns_first)
          ? detail::convolve_columns(detail::convolve_rows(source, new_width, filter, options.edge), new_height, filter,
                                     options.edge)
          : detail::convolve_rows(detail::convolve_columns(source, new_height, filter, options.edge), new_width, filter,
                                  options.edge);
  return detail::encode<T>(result, options);
}

}  // namespace trysac::image_resampler
