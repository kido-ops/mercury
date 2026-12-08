// mercury_stylized_facts - measure the simulated market like a real one.
//
//   mercury_stylized_facts [steps=2340000] [seed=42] > web/research/stylized.json
//
// Default is ten 6.5-hour sessions. Prints a JSON document on stdout and a
// human-readable summary on stderr.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include <cstring>
#include <string_view>

#include "mercury/sim/param_names.hpp"
#include "mercury/sim/stylized.hpp"

namespace {

template <typename T> void array(const char* name, const std::vector<T>& v, bool comma = true) {
  std::printf("\"%s\":[", name);
  for (std::size_t i = 0; i < v.size(); ++i) {
    std::printf("%s%.6g", i ? "," : "", static_cast<double>(v[i]));
  }
  std::printf("]%s\n", comma ? "," : "");
}

} // namespace

int main(int argc, char** argv) {
  const std::uint64_t steps = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 2'340'000;
  mercury::sim::Params params;
  if (argc > 2) {
    params.seed = std::strtoull(argv[2], nullptr, 10);
  }
  for (int i = 3; i < argc; ++i) { // name=value overrides
    const char* eq = std::strchr(argv[i], '=');
    if (eq == nullptr ||
        !mercury::sim::set_param(params,
                                 std::string_view(argv[i], static_cast<std::size_t>(eq - argv[i])),
                                 std::strtod(eq + 1, nullptr))) {
      std::fprintf(stderr, "unknown override: %s\n", argv[i]);
      return 2;
    }
  }
  const auto f = mercury::sim::measure_stylized_facts(params, steps);

  std::printf("{\"steps\":%llu,\"seed\":%llu,\"return_horizon\":%llu,\"returns\":%llu,\n",
              static_cast<unsigned long long>(f.steps),
              static_cast<unsigned long long>(params.seed),
              static_cast<unsigned long long>(f.return_horizon),
              static_cast<unsigned long long>(f.returns));
  std::printf("\"excess_kurtosis\":%.4f,\"tail_exponent\":%.4f,\"sign_acf_gamma\":%.4f,"
              "\"impact_delta\":%.4f,\"metaorders\":%llu,\n",
              f.excess_kurtosis, f.tail_exponent, f.sign_acf_gamma, f.impact_delta,
              static_cast<unsigned long long>(f.metaorders));
  array("return_acf_lags", f.return_acf_lags);
  array("return_acf", f.return_acf);
  array("abs_acf_lags", f.abs_acf_lags);
  array("abs_acf", f.abs_acf);
  array("sign_acf_lags", f.sign_acf_lags);
  array("sign_acf", f.sign_acf);
  array("impact_size", f.impact_size);
  array("impact_ticks", f.impact_ticks);
  array("impact_count", f.impact_count);
  array("intraday_volume_share", f.intraday_volume_share);
  array("intraday_spread", f.intraday_spread);
  array("hist_edges", f.hist_edges);
  array("hist_density", f.hist_density, false);
  std::printf("}\n");

  std::fprintf(stderr,
               "1-min returns        %llu\n"
               "excess kurtosis      %.2f   (Gaussian 0; real equities >> 0)\n"
               "tail exponent        %.2f   (real equities ~3, 'inverse cubic law')\n"
               "return ACF lag 1     %+.3f  (real: ~0)\n"
               "|return| ACF lag 1   %+.3f  lag %llu: %+.3f  (real: positive, slow decay)\n"
               "sign ACF gamma       %.2f   (real stocks ~0.5)\n"
               "impact delta         %.2f   over %llu metaorders (real ~0.5, square-root law)\n",
               static_cast<unsigned long long>(f.returns), f.excess_kurtosis, f.tail_exponent,
               f.return_acf.empty() ? 0.0 : f.return_acf[0], f.abs_acf.empty() ? 0.0 : f.abs_acf[0],
               static_cast<unsigned long long>(f.abs_acf_lags.empty() ? 0 : f.abs_acf_lags.back()),
               f.abs_acf.empty() ? 0.0 : f.abs_acf.back(), f.sign_acf_gamma, f.impact_delta,
               static_cast<unsigned long long>(f.metaorders));
  return 0;
}
