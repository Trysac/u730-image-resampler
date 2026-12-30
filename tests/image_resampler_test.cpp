#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "trysac/image_resampler/image_resampler.hpp"

namespace ir = trysac::image_resampler;

namespace {

using ir::Alpha;
using ir::Edge;
using ir::Filter;
using ir::Image;
using ir::ImageView;
using ir::Options;
using ir::ResizeError;
using Code = ir::ResizeError::Code;

struct Size {
  std::size_t width = 0;
  std::size_t height = 0;
};

// Builds a deterministic generator from a fixed seed.
std::mt19937 make_rng(std::uint32_t seed) { return std::mt19937(seed); }

std::size_t pick(std::mt19937& rng, std::size_t count) { return static_cast<std::size_t>(rng()) % count; }

template <typename T>
Image<T> make_image(std::size_t width, std::size_t height, std::size_t channels, const std::vector<T>& values) {
  Image<T> image(width, height, channels);
  std::size_t next = 0;
  for (std::size_t y = 0; y < height; ++y) {
    for (std::size_t x = 0; x < width; ++x) {
      for (std::size_t channel = 0; channel < channels; ++channel) {
        image.set(y, x, channel, values.at(next));
        ++next;
      }
    }
  }
  return image;
}

template <typename T>
std::vector<T> pixels(const ImageView<T>& image) {
  std::vector<T> values;
  for (std::size_t y = 0; y < image.height(); ++y) {
    for (std::size_t x = 0; x < image.width(); ++x) {
      for (std::size_t channel = 0; channel < image.channels(); ++channel) {
        values.push_back(image.at(y, x, channel));
      }
    }
  }
  return values;
}

// The value that means 1.0 in a pixel type.
template <typename T>
double full_scale() {
  return std::integral<T> ? static_cast<double>(std::numeric_limits<T>::max()) : 1.0;
}

// Random pixels, where a quarter of the values are 0 and a quarter are the full scale. Float colours reach 4.0.
template <typename T>
Image<T> random_image(std::mt19937& rng, Size size, std::size_t channels) {
  std::vector<T> values;
  for (std::size_t i = 0; i < size.width * size.height * channels; ++i) {
    const std::size_t kind = pick(rng, 4);
    const bool is_alpha = channels % 2 == 0 && i % channels == channels - 1;
    const double top = (std::integral<T> || is_alpha) ? 1.0 : 4.0;
    const double part = static_cast<double>(pick(rng, 65536)) / 65535.0;
    double value = part * top;
    if (kind < 2) {
      value = (kind == 0) ? 0.0 : 1.0;
    }
    values.push_back(static_cast<T>(value * full_scale<T>()));
  }
  return make_image(size.width, size.height, channels, values);
}

template <typename T>
Image<T> mirrored(const ImageView<T>& image) {
  Image<T> result(image.width(), image.height(), image.channels());
  for (std::size_t y = 0; y < image.height(); ++y) {
    for (std::size_t x = 0; x < image.width(); ++x) {
      for (std::size_t channel = 0; channel < image.channels(); ++channel) {
        result.set(image.height() - 1 - y, image.width() - 1 - x, channel, image.at(y, x, channel));
      }
    }
  }
  return result;
}

template <typename Action>
std::optional<Code> error_code(const Action& action) {
  try {
    action();
  } catch (const ResizeError& error) {
    return error.code();
  }
  return std::nullopt;
}

// ---- The reference: one direct 2D sum in double precision, which shares no code with the library. ----

// The two-parameter cubic of Mitchell and Netravali: (0, 1/2) is Catmull-Rom and (1/3, 1/3) is Mitchell.
double naive_cubic(double x, double b, double c) {
  if (x < 1.0) {
    return (((12.0 - (9.0 * b) - (6.0 * c)) * x * x * x) + ((-18.0 + (12.0 * b) + (6.0 * c)) * x * x) +
            (6.0 - (2.0 * b))) /
           6.0;
  }
  if (x < 2.0) {
    return (((-b - (6.0 * c)) * x * x * x) + (((6.0 * b) + (30.0 * c)) * x * x) + (((-12.0 * b) - (48.0 * c)) * x) +
            ((8.0 * b) + (24.0 * c))) /
           6.0;
  }
  return 0.0;
}

double naive_sinc(double x) { return (x == 0.0) ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x); }

// The distance is numerator / denominator, so the border of the box is exact.
double naive_weight(Filter filter, std::int64_t numerator, std::int64_t denominator) {
  const double x = static_cast<double>(std::abs(numerator)) / static_cast<double>(denominator);
  switch (filter) {
    case Filter::Box:
      return (2 * std::abs(numerator) <= denominator) ? 1.0 : 0.0;
    case Filter::Bilinear:
      return std::max(0.0, 1.0 - x);
    case Filter::CatmullRom:
      return naive_cubic(x, 0.0, 0.5);
    case Filter::Mitchell:
      return naive_cubic(x, 1.0 / 3.0, 1.0 / 3.0);
    case Filter::Lanczos3:
      return (x < 3.0) ? naive_sinc(x) * naive_sinc(x / 3.0) : 0.0;
  }
  return 0.0;
}

// Walks back into the image one step at a time.
std::size_t naive_edge(std::int64_t i, std::int64_t length, Edge edge) {
  while (i < 0 || i >= length) {
    if (edge == Edge::Clamp || length == 1) {
      i = (i < 0) ? 0 : length - 1;
    } else if (edge == Edge::Wrap) {
      i += (i < 0) ? length : -length;
    } else {
      i = (i < 0) ? -i : (2 * (length - 1)) - i;
    }
  }
  return static_cast<std::size_t>(i);
}

struct Sample {
  std::size_t index = 0;
  double weight = 0.0;
};

std::vector<Sample> naive_samples(std::size_t out, std::size_t from, std::size_t to, Filter filter, Edge edge) {
  const auto source = static_cast<std::int64_t>(from);
  const auto target = static_cast<std::int64_t>(to);
  const std::int64_t reach = (4 * ((source / target) + 1)) + 1;
  const std::int64_t middle = static_cast<std::int64_t>(out) * source / target;
  std::vector<Sample> samples;
  for (std::int64_t i = middle - reach; i <= middle + reach; ++i) {
    // (i + 0.5) / source - (out + 0.5) / target, in units of the wider pixel.
    const std::int64_t numerator = (((2 * i) + 1) * target) - (((2 * static_cast<std::int64_t>(out)) + 1) * source);
    const double weight = naive_weight(filter, numerator, 2 * std::max(source, target));
    if (weight != 0.0) {
      samples.push_back(Sample{.index = naive_edge(i, source, edge), .weight = weight});
    }
  }
  return samples;
}

// Compares the weight of each source pixel with the reference samples, which are not normalized.
double largest_weight_error(const std::vector<double>& weights, const std::vector<Sample>& samples) {
  std::vector<double> expected(weights.size(), 0.0);
  double total = 0.0;
  for (const Sample& sample : samples) {
    expected.at(sample.index) += sample.weight;
    total += sample.weight;
  }
  double largest = 0.0;
  for (std::size_t i = 0; i < weights.size(); ++i) {
    largest = std::max(largest, std::abs(weights.at(i) - (expected.at(i) / total)));
  }
  return largest;
}

double naive_decode(double v) { return (v <= 0.04045) ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

double naive_encode(double v) {
  const double limited = std::clamp(v, 0.0, 1.0);
  return (limited <= 0.0031308) ? limited * 12.92 : (1.055 * std::pow(limited, 1.0 / 2.4)) - 0.055;
}

// Returns the result in the scale of the pixel type, not rounded.
template <typename T>
std::vector<double> naive_resize(const ImageView<T>& image, Size size, Filter filter, const Options& options) {
  const std::size_t channels = image.channels();
  const bool has_alpha = channels % 2 == 0;
  const bool linear = options.linear_light && std::integral<T>;
  const bool straight = options.alpha == Alpha::Straight;
  std::vector<double> result;
  for (std::size_t y = 0; y < size.height; ++y) {
    const std::vector<Sample> rows = naive_samples(y, image.height(), size.height, filter, options.edge);
    for (std::size_t x = 0; x < size.width; ++x) {
      const std::vector<Sample> columns = naive_samples(x, image.width(), size.width, filter, options.edge);
      std::vector<double> sums(channels, 0.0);
      double total = 0.0;
      for (const Sample& row : rows) {
        for (const Sample& column : columns) {
          const double weight = row.weight * column.weight;
          total += weight;
          const double alpha =
              has_alpha ? static_cast<double>(image.at(row.index, column.index, channels - 1)) / full_scale<T>() : 1.0;
          for (std::size_t channel = 0; channel < channels; ++channel) {
            double value = static_cast<double>(image.at(row.index, column.index, channel)) / full_scale<T>();
            if (!has_alpha || channel < channels - 1) {
              if (straight) {
                value = (linear ? naive_decode(value) : value) * alpha;
              } else if (linear) {
                value = (alpha > 0.0) ? naive_decode(std::min(1.0, value / alpha)) * alpha : 0.0;
              }
            }
            sums.at(channel) += weight * value;
          }
        }
      }
      const double alpha = has_alpha ? sums.back() / total : 1.0;
      for (std::size_t channel = 0; channel < channels; ++channel) {
        double value = sums.at(channel) / total;
        if ((!has_alpha || channel < channels - 1) && (straight || linear)) {
          value = (alpha > 0.0) ? value / alpha : 0.0;
          value = linear ? naive_encode(value) : value;
          value = straight ? value : value * std::min(alpha, 1.0);
        }
        value = std::integral<T> ? std::clamp(value, 0.0, 1.0) : value;
        result.push_back(value * full_scale<T>());
      }
    }
  }
  return result;
}

// Resizes one random image both ways and returns the largest difference. A straight colour is a quotient by alpha, so
// it is compared only where the result is at least 1/16 opaque; alpha itself is always compared.
template <typename T>
double largest_difference(std::mt19937& rng, std::size_t round) {
  const Filter filter =
      std::vector<Filter>{Filter::Box, Filter::Bilinear, Filter::CatmullRom, Filter::Mitchell, Filter::Lanczos3}.at(
          round % 5);
  const Options options{
      .linear_light = pick(rng, 2) == 0,
      .alpha = (pick(rng, 2) == 0) ? Alpha::Straight : Alpha::Premultiplied,
      .edge = std::vector<Edge>{Edge::Clamp, Edge::Mirror, Edge::Wrap}.at(pick(rng, 3)),
  };
  const std::size_t channels = 1 + pick(rng, 4);
  const Size from{.width = 1 + pick(rng, 12), .height = 1 + pick(rng, 12)};
  // One pixel wider than the source at least, so the size always changes and the filter always runs.
  const Size to{.width = ((from.width + 1 + pick(rng, 12)) % 14) + 1, .height = 1 + pick(rng, 14)};
  const Image<T> image = random_image<T>(rng, from, channels);
  const std::vector<T> actual = pixels(ir::resize(image, to.width, to.height, filter, options));
  const std::vector<double> expected = naive_resize(image, to, filter, options);
  double largest = 0.0;
  for (std::size_t i = 0; i < expected.size(); ++i) {
    const std::size_t last = (i - (i % channels)) + channels - 1;
    const bool comparable = channels % 2 == 1 || i == last || expected.at(last) >= full_scale<T>() / 16.0;
    if (comparable) {
      largest = std::max(largest, std::abs(static_cast<double>(actual.at(i)) - expected.at(i)));
    }
  }
  return largest;
}

std::string read_file(const std::string& path) {
  const std::ifstream file(path, std::ios::binary);
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

std::string trimmed(const std::string& line) {
  constexpr std::string_view blanks = " \t\r";
  const std::size_t first = line.find_first_not_of(blanks);
  return (first == std::string::npos) ? std::string() : line.substr(first, line.find_last_not_of(blanks) - first + 1);
}

// Prints how long the library and the reference take for the same work. Nothing asserts a time.
void print_timing_comparison() {
  std::mt19937 rng = make_rng(7);
  const Image<std::uint8_t> image = random_image<std::uint8_t>(rng, Size{.width = 240, .height = 135}, 3);
  const Size size{.width = 80, .height = 45};
  using Clock = std::chrono::steady_clock;
  const auto start = Clock::now();
  const auto separable = pixels(ir::resize(image, size.width, size.height, Filter::Lanczos3));
  const auto middle = Clock::now();
  const auto direct = naive_resize(image, size, Filter::Lanczos3, Options{});
  const auto end = Clock::now();
  using Milliseconds = std::chrono::duration<double, std::milli>;
  std::cout << "240x135 to 80x45, RGB, Lanczos3: resize " << Milliseconds(middle - start).count()
            << " ms, naive_resize " << Milliseconds(end - middle).count() << " ms (" << separable.size() << " and "
            << direct.size() << " values)\n";
}

}  // namespace

TEST_CASE("kernel values are the known ones", "[kernel]") {
  INFO("The Mitchell kernel at zero is 8.0/9.0");
  CHECK(ir::kernel(Filter::Box, 0) == Catch::Approx(1.0));
  CHECK(ir::kernel(Filter::Bilinear, 0) == Catch::Approx(1.0));
  CHECK(ir::kernel(Filter::CatmullRom, 0) == Catch::Approx(1.0));
  CHECK(ir::kernel(Filter::Mitchell, 0) == Catch::Approx(8.0 / 9.0).epsilon(1e-12));
  CHECK(ir::kernel(Filter::Lanczos3, 0) == Catch::Approx(1.0));

  CHECK(ir::kernel(Filter::Box, 0.51) == 0.0);
  CHECK(ir::kernel(Filter::Bilinear, -0.25) == Catch::Approx(0.75));
  CHECK(ir::kernel(Filter::CatmullRom, 1.5) == Catch::Approx(-0.0625));
  CHECK(ir::kernel(Filter::Mitchell, 1.0) == Catch::Approx(1.0 / 18.0));
  CHECK(ir::kernel(Filter::Lanczos3, 1.5) == Catch::Approx(-0.1350949));
  const auto filter = GENERATE(Filter::Box, Filter::Bilinear, Filter::CatmullRom, Filter::Mitchell, Filter::Lanczos3);
  CHECK(ir::kernel(filter, 3.5) == 0.0);
}

TEST_CASE("resize returns an image of the same type and the new size", "[resize]") {
  std::mt19937 rng = make_rng(1);
  const Image<std::uint8_t> image = random_image<std::uint8_t>(rng, Size{.width = 64, .height = 40}, 3);
  const Image<std::uint8_t> result = resize(image, 320, 200, Filter::Lanczos3);
  CHECK(result.width() == 320);
  CHECK(result.height() == 200);
  CHECK(result.channels() == 3);
  CHECK(result.stride_bytes() == 960);
}

TEST_CASE("the weights of each output pixel add up to 1", "[resize]") {
  const auto filter = GENERATE(Filter::Box, Filter::Bilinear, Filter::CatmullRom, Filter::Mitchell, Filter::Lanczos3);
  const auto edge = GENERATE(Edge::Clamp, Edge::Mirror, Edge::Wrap);
  for (const Size lengths : {
           Size{.width = 1, .height = 9},
           Size{.width = 9, .height = 1},
           Size{.width = 7, .height = 5},
           Size{.width = 5, .height = 7},
           Size{.width = 100, .height = 3},
           Size{.width = 3, .height = 100},
       }) {
    for (std::size_t out = 0; out < lengths.height; ++out) {
      const auto window = ir::detail::make_window(out, lengths.width, lengths.height, filter);
      std::vector<double> weights(lengths.width, 0.0);
      double sum = 0.0;
      for (const auto& tap : ir::detail::make_taps(window, lengths.width, edge)) {
        weights.at(tap.index) += tap.weight;
        sum += tap.weight;
      }
      CHECK(std::abs(sum - 1.0) < 1e-6);
      CHECK(largest_weight_error(weights, naive_samples(out, lengths.width, lengths.height, filter, edge)) < 1e-6);
    }
  }
}

TEST_CASE("an image of one colour keeps that colour exactly", "[resize]") {
  const auto filter = GENERATE(Filter::Box, Filter::Bilinear, Filter::CatmullRom, Filter::Mitchell, Filter::Lanczos3);
  const auto linear = GENERATE(false, true);
  const auto size =
      GENERATE(Size{.width = 5, .height = 7}, Size{.width = 16, .height = 16}, Size{.width = 31, .height = 40});
  const Image<std::uint8_t> image = make_image<std::uint8_t>(16, 16, 1, std::vector<std::uint8_t>(256, 123));
  const auto result = ir::resize(image, size.width, size.height, filter, Options{.linear_light = linear});
  CHECK(pixels(result) == std::vector<std::uint8_t>(size.width * size.height, 123));
}

TEST_CASE("a reduced chequerboard is even grey", "[resize]") {
  const auto filter = GENERATE(Filter::Box, Filter::Bilinear, Filter::CatmullRom, Filter::Mitchell, Filter::Lanczos3);
  std::vector<std::uint8_t> board;
  board.reserve(4096);
  for (std::size_t i = 0; i < 4096; ++i) {
    board.push_back((((i / 64) + i) % 2 == 0) ? 255 : 0);
  }
  // Wrap continues the pattern past the edges, so every output pixel sees the same surroundings.
  const auto result = ir::resize(make_image<std::uint8_t>(64, 64, 1, board), 8, 8, filter, Options{.edge = Edge::Wrap});
  for (const std::uint8_t value : pixels(result)) {
    CHECK(std::abs(static_cast<int>(value) - 128) <= 1);
  }
}

TEST_CASE("a mirrored image gives the mirror of the result", "[resize]") {
  // Pixel centres are at x + 0.5, so mirroring the input mirrors the result.
  INFO("pixel centres are at x + 0.5");
  const auto filter = GENERATE(Filter::Box, Filter::Bilinear, Filter::CatmullRom, Filter::Mitchell, Filter::Lanczos3);
  const auto edge = GENERATE(Edge::Clamp, Edge::Mirror, Edge::Wrap);
  const auto size = GENERATE(Size{.width = 3, .height = 4}, Size{.width = 4, .height = 3},
                             Size{.width = 6, .height = 5}, Size{.width = 17, .height = 11});
  std::mt19937 rng = make_rng(2);
  const auto image = random_image<float>(rng, Size{.width = 8, .height = 6}, 1);
  const auto direct = pixels(mirrored(ir::resize(image, size.width, size.height, filter, Options{.edge = edge})));
  const auto swapped = pixels(ir::resize(mirrored(image), size.width, size.height, filter, Options{.edge = edge}));
  for (std::size_t i = 0; i < direct.size(); ++i) {
    CHECK(swapped.at(i) == Catch::Approx(direct.at(i)).margin(1e-5));
  }
}

TEST_CASE("each edge mode reads its own neighbours of a 4x1 image", "[edge]") {
  const auto image = make_image<std::uint8_t>(4, 1, 1, {0, 80, 160, 240});
  const auto first_and_last = [&image](Edge edge) {
    const auto row = pixels(ir::resize(image, 8, 1, Filter::Bilinear, Options{.edge = edge}));
    return std::pair<int, int>(row.front(), row.back());
  };
  // The outer pixels take 3/4 of the edge pixel and 1/4 of the pixel beyond it.
  CHECK(first_and_last(Edge::Clamp) == std::pair<int, int>(0, 240));
  CHECK(first_and_last(Edge::Mirror) == std::pair<int, int>(20, 220));
  CHECK(first_and_last(Edge::Wrap) == std::pair<int, int>(60, 180));

  const auto position = [](std::int64_t i, Edge edge) { return ir::detail::apply_edge(i, 4, edge); };
  CHECK(position(-9, Edge::Clamp) == 0);
  CHECK(position(9, Edge::Clamp) == 3);
  CHECK(position(-4, Edge::Mirror) == 2);
  CHECK(position(7, Edge::Mirror) == 1);
  CHECK(position(-5, Edge::Wrap) == 3);
  CHECK(position(9, Edge::Wrap) == 1);
}

TEST_CASE("black and white in equal parts give 188 in linear light and 128 without it", "[linear]") {
  const auto image = make_image<std::uint8_t>(2, 1, 1, {0, 255});
  CHECK(ir::resize(image, 1, 1, Filter::Box, Options{.linear_light = true}).at(0, 0, 0) == 188);
  CHECK(ir::resize(image, 1, 1, Filter::Box).at(0, 0, 0) == 128);
}

TEST_CASE("linear light does not change alpha", "[linear][alpha]") {
  const auto mode = GENERATE(Alpha::Straight, Alpha::Premultiplied);
  // One invisible pixel and three opaque white ones: alpha is 0.75, which is 191 without any conversion.
  const auto image = make_image<std::uint8_t>(4, 1, 2, {0, 0, 255, 255, 255, 255, 255, 255});
  const auto result = ir::resize(image, 1, 1, Filter::Box, Options{.linear_light = true, .alpha = mode});
  CHECK(result.at(0, 0, 1) == 191);
  CHECK(result.at(0, 0, 0) == ((mode == Alpha::Straight) ? 255 : 191));
}

TEST_CASE("an invisible red pixel does not colour its neighbours", "[alpha]") {
  const auto image = make_image<std::uint8_t>(2, 1, 4, {255, 0, 0, 0, 0, 0, 255, 255});
  const Options straight{.alpha = Alpha::Straight};
  CHECK(pixels(ir::resize(image, 1, 1, Filter::Box, straight)) == std::vector<std::uint8_t>{0, 0, 255, 128});
  // Premultiplied pixels are averaged as they are.
  const auto kept = ir::resize(image, 1, 1, Filter::Box, Options{.alpha = Alpha::Premultiplied});
  CHECK(pixels(kept) == std::vector<std::uint8_t>{128, 0, 128, 128});
}

TEST_CASE("a fully transparent result has no colour", "[alpha]") {
  const auto mode = GENERATE(Alpha::Straight, Alpha::Premultiplied);
  const auto linear = GENERATE(false, true);
  const auto image = make_image<std::uint8_t>(2, 1, 2, {200, 0, 100, 0});
  const auto result = ir::resize(image, 1, 1, Filter::Box, Options{.linear_light = linear, .alpha = mode});
  CHECK(pixels(result) == std::vector<std::uint8_t>{0, 0});
}

TEST_CASE("the third channel of an RGB image is a colour, not alpha", "[alpha]") {
  const auto image = make_image<std::uint8_t>(2, 1, 3, {200, 100, 0, 100, 50, 0});
  CHECK(pixels(ir::resize(image, 1, 1, Filter::Box)) == std::vector<std::uint8_t>{150, 75, 0});
}

TEST_CASE("the same size returns equal pixels", "[resize]") {
  const auto filter = GENERATE(Filter::Box, Filter::Bilinear, Filter::CatmullRom, Filter::Lanczos3);
  const auto linear = GENERATE(false, true);
  std::mt19937 rng = make_rng(3);
  const auto image = random_image<std::uint8_t>(rng, Size{.width = 9, .height = 5}, 4);
  CHECK(pixels(ir::resize(image, 9, 5, filter, Options{.linear_light = linear})) == pixels(image));
}

TEST_CASE("Mitchell blurs an image of the same size", "[resize]") {
  const auto image = make_image<std::uint8_t>(3, 1, 1, {0, 180, 0});
  CHECK(pixels(ir::resize(image, 3, 1, Filter::Mitchell)) == std::vector<std::uint8_t>{10, 160, 10});
}

TEST_CASE("invalid input throws ResizeError with its code", "[errors]") {
  const std::vector<std::uint16_t> data(64, 0);
  const auto resized = [&data](std::size_t width, std::size_t height, std::size_t channels, std::size_t stride) {
    return error_code([&] {
      std::ignore =
          ir::resize(ImageView<std::uint16_t>(data.data(), width, height, channels, stride), 2, 2, Filter::Box);
    });
  };
  constexpr std::size_t huge = std::size_t{1} << 32U;
  CHECK(resized(4, 4, 1, 8) == std::nullopt);
  CHECK(resized(0, 4, 1, 8) == Code::ZeroSize);
  CHECK(resized(4, 0, 1, 8) == Code::ZeroSize);
  CHECK(resized(4, 4, 0, 8) == Code::UnsupportedChannels);
  CHECK(resized(4, 4, 5, 40) == Code::UnsupportedChannels);
  CHECK(resized(4, 4, 1, 7) == Code::StrideTooSmall);
  CHECK(resized(4, 4, 1, 9) == Code::StrideMisaligned);
  CHECK(resized(ir::max_pixels, 2, 1, ir::max_pixels * 2) == Code::TooManyPixels);
  CHECK(resized(huge, huge, 1, huge * 2) == Code::TooManyPixels);
  CHECK(resized(1, 4, 1, std::numeric_limits<std::size_t>::max() - 1) == Code::InvalidImage);
  CHECK(error_code([] { std::ignore = ir::resize(ImageView<float>(nullptr, 1, 1, 1, 4), 2, 2, Filter::Box); }) ==
        Code::InvalidImage);

  const Image<std::uint8_t> image(2, 2, 1);
  const auto target = [&image](std::size_t width, std::size_t height) {
    return error_code([&] { std::ignore = ir::resize(image, width, height, Filter::Box); });
  };
  CHECK(target(0, 1) == Code::ZeroSize);
  CHECK(target(1, 0) == Code::ZeroSize);
  CHECK(target(ir::max_pixels, 2) == Code::TooManyPixels);
  CHECK(target(huge, huge) == Code::TooManyPixels);
  CHECK(error_code([] { const Image<float> bad(huge, huge, 4); }) == Code::TooManyPixels);
  CHECK(error_code([] { const Image<float> bad(1, 1, 5); }) == Code::UnsupportedChannels);
}

TEST_CASE("pixel access outside the image throws", "[errors]") {
  Image<std::uint8_t> image(2, 2, 1);
  CHECK_THROWS_AS(image.at(2, 0, 0), std::out_of_range);
  CHECK_THROWS_AS(image.at(0, 2, 0), std::out_of_range);
  CHECK_THROWS_AS(image.set(0, 0, 1, 7), std::out_of_range);
}

TEST_CASE("a moved-from image is empty", "[resize]") {
  Image<std::uint8_t> source = make_image<std::uint8_t>(2, 1, 1, {1, 2});
  Image<std::uint8_t> target(1, 1, 1);
  const Image<std::uint8_t>& emptied = source;
  target = std::move(source);
  CHECK(pixels(target) == std::vector<std::uint8_t>{1, 2});
  CHECK(emptied.width() == 0);
  CHECK(error_code([&emptied] { std::ignore = ir::resize(emptied, 1, 1, Filter::Box); }) == Code::ZeroSize);
}

TEST_CASE("the padding at the end of each row is not read as pixels", "[resize]") {
  const std::vector<std::uint8_t> padded = {10, 20, 255, 255, 30, 40, 255, 255};
  const ImageView<std::uint8_t> view(padded.data(), 2, 2, 1, 4);
  CHECK(pixels(ir::resize(view, 1, 1, Filter::Box)) == std::vector<std::uint8_t>{25});
  CHECK(pixels(ir::resize(view, 2, 2, Filter::Box)) == std::vector<std::uint8_t>{10, 20, 30, 40});
}

TEST_CASE("float pixels are not clamped and ignore linear_light", "[float]") {
  const auto image = make_image<float>(2, 1, 1, {-1.0F, 4.0F});
  CHECK(ir::resize(image, 1, 1, Filter::Box, Options{.linear_light = true}).at(0, 0, 0) == 1.5F);
}

TEST_CASE("a column becomes a row through the small intermediate", "[resize]") {
  // Rows first would need 30000 x 30000 pixels between the passes; columns first needs one.
  std::vector<std::uint8_t> column(30000, 0);
  std::ranges::fill_n(column.begin(), 15000, std::uint8_t{200});
  const auto result = ir::resize(make_image<std::uint8_t>(1, 30000, 1, column), 30000, 1, Filter::Box);
  CHECK(pixels(result) == std::vector<std::uint8_t>(30000, 100));
}

TEST_CASE("a window too wide to keep in memory gives the same result", "[resize]") {
  // Lanczos3 reads 6 * 180000 samples for the only pixel, more than max_cached_taps.
  constexpr std::size_t length = 180000;
  REQUIRE(ir::detail::make_window(0, length, 1, Filter::Lanczos3).count() > ir::detail::max_cached_taps);
  std::mt19937 rng = make_rng(4);
  const auto row = random_image<float>(rng, Size{.width = length, .height = 1}, 1);
  const auto column = make_image<float>(1, length, 1, pixels(row));
  const double expected = naive_resize(row, Size{.width = 1, .height = 1}, Filter::Lanczos3, Options{}).at(0);
  CHECK(ir::resize(row, 1, 1, Filter::Lanczos3).at(0, 0, 0) == Catch::Approx(expected).margin(1e-4));
  CHECK(ir::resize(column, 1, 1, Filter::Lanczos3).at(0, 0, 0) == Catch::Approx(expected).margin(1e-4));
}

TEST_CASE("the two-pass result equals naive_resize within one level", "[consistency]") {
  std::mt19937 rng = make_rng(20260101);
  for (std::size_t round = 0; round < 200; ++round) {
    INFO("round " << round);
    CHECK(largest_difference<std::uint8_t>(rng, round) <= 1.0);
    CHECK(largest_difference<std::uint16_t>(rng, round) <= 1.0);
    CHECK(largest_difference<float>(rng, round) <= 1e-4);
  }
}

TEST_CASE("timing comparison", "[timing]") {
  print_timing_comparison();
  SUCCEED("the numbers are printed, not asserted");
}

TEST_CASE("the README example runs as written", "[readme]") {
  // A 2x2 image, RGBA: an opaque orange column and an invisible one.
  ir::Image<std::uint8_t> image(2, 2, 4);
  for (std::size_t y = 0; y < image.height(); ++y) {
    image.set(y, 0, 0, 255);
    image.set(y, 0, 1, 128);
    image.set(y, 0, 3, 255);
  }

  const ir::Options options{.linear_light = true, .edge = ir::Edge::Mirror};
  const ir::Image<std::uint8_t> resized = ir::resize(image, 100, 100, ir::Filter::Lanczos3, options);

  // The orange stays orange up to the transparent side.
  const bool orange = resized.at(50, 45, 0) == 255 && resized.at(50, 45, 1) == 128;
  CHECK(orange);

  const std::string source = read_file("tests/image_resampler_test.cpp");
  const std::string readme = read_file("README.md");
  const std::string opening = "```cpp\n";
  const std::size_t start = readme.find(opening);
  REQUIRE(start != std::string::npos);
  std::istringstream block(
      readme.substr(start + opening.size(), readme.find("```", start + 3) - start - opening.size()));
  std::size_t compared = 0;
  for (std::string line; std::getline(block, line);) {
    const std::string text = trimmed(line);
    if (!text.empty() && !text.starts_with("#include")) {
      INFO(text);
      CHECK(source.find(text) != std::string::npos);
      ++compared;
    }
  }
  CHECK(compared > 8);
}
