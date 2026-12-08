#ifndef MERCURY_SIM_RNG_HPP
#define MERCURY_SIM_RNG_HPP

#include <cmath>
#include <cstdint>

namespace mercury::sim {

/// Deterministic, platform-independent pseudo-random generator for the market
/// simulator: xoshiro256** seeded through splitmix64.
///
/// Why not <random>? The standard *engines* are portable, but the standard
/// *distributions* (normal, exponential, uniform_real...) are
/// implementation-defined, so the same seed produces different streams on
/// libstdc++, libc++ and Emscripten. The simulator promises a bit-identical
/// trade tape on every platform it runs on (native arm64/x86-64 and wasm32),
/// so every distribution used here is built only from integer operations and
/// IEEE-754 basic arithmetic (+ - * /), which are correctly rounded everywhere.
/// Transcendental functions (log, exp, cos) are deliberately avoided.
class Rng {
public:
  explicit constexpr Rng(std::uint64_t seed) noexcept {
    for (auto& word : s_) {
      seed += 0x9E3779B97F4A7C15ULL;
      std::uint64_t z = seed;
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
      word = z ^ (z >> 31);
    }
  }

  /// Next raw 64-bit output (xoshiro256**).
  constexpr std::uint64_t next() noexcept {
    const std::uint64_t result = rotl(s_[1] * 5, 7) * 9;
    const std::uint64_t t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = rotl(s_[3], 45);
    return result;
  }

  /// Uniform double in [0, 1) with 53 bits of precision (exact conversion).
  constexpr double uniform() noexcept { return static_cast<double>(next() >> 11) * 0x1.0p-53; }

  /// Uniform integer in [0, n). Modulo bias is below 2^-50 for every n the
  /// simulator uses (n < 2^14), which is far beneath anything observable.
  constexpr std::uint64_t below(std::uint64_t n) noexcept { return n == 0 ? 0 : next() % n; }

  /// Bernoulli trial with success probability p.
  constexpr bool chance(double p) noexcept { return uniform() < p; }

  /// Approximately standard normal: Irwin-Hall sum of 12 uniforms, minus 6.
  /// Mean 0, variance exactly 1, tails truncated at +/-6 sigma. Chosen over
  /// Box-Muller because it needs no log/sqrt/cos and is therefore bit-exact
  /// across platforms.
  constexpr double normal() noexcept {
    double sum = 0.0;
    for (int i = 0; i < 12; ++i) {
      sum += uniform();
    }
    return sum - 6.0;
  }

  /// Pareto(x_min, alpha = 2): x_min / sqrt(U). Tail P(X > x) ~ x^-2.
  /// sqrt is a correctly-rounded IEEE-754 basic operation, so this stays
  /// bit-exact across platforms.
  double pareto2(double x_min) noexcept { return x_min / std::sqrt(uniform_open()); }

  /// Pareto(x_min, alpha = 1.5): x_min * U^(-2/3) = x_min * cbrt(1/U)^2.
  /// std::cbrt is not guaranteed correctly rounded, so the cube root is
  /// computed with a fixed number of Newton steps using only + - * /.
  /// alpha = 1.5 is the empirical tail of large-order (metaorder) sizes, and
  /// the exponent that makes the sign of order flow long-memory (Lillo-Farmer).
  double pareto15(double x_min) noexcept {
    const double inv = 1.0 / uniform_open();
    const double root = cbrt_newton(inv);
    return x_min * root * root;
  }

private:
  /// Uniform in (0, 1]: never zero, so 1/U and 1/sqrt(U) are finite.
  double uniform_open() noexcept { return static_cast<double>((next() >> 11) + 1) * 0x1.0p-53; }

  /// Cube root of x >= 1 by Newton's method from a power-of-two starting point.
  /// The starting guess is found by integer halving (exact), then 8 Newton
  /// steps converge to full double precision for every x in [1, 2^53].
  static double cbrt_newton(double x) noexcept {
    double y = 1.0;
    double cube = 1.0;
    while (cube * 8.0 <= x) { // y = largest power of two with y^3 <= x
      y *= 2.0;
      cube *= 8.0;
    }
    for (int i = 0; i < 8; ++i) {
      y = (2.0 * y + x / (y * y)) / 3.0;
    }
    return y;
  }

  static constexpr std::uint64_t rotl(std::uint64_t x, int k) noexcept {
    return (x << k) | (x >> (64 - k));
  }

  std::uint64_t s_[4]{};
};

} // namespace mercury::sim

#endif // MERCURY_SIM_RNG_HPP
