// itch_stats - stylized facts of a real Nasdaq trading day, from raw ITCH 5.0.
//
//   curl -s https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/12302019.NASDAQ_ITCH50.gz \
//     | gunzip -c | ./itch_stats AAPL MSFT ... > web/research/data/nasdaq.json
//
// Reads the binary feed from stdin as it streams, so the multi-gigabyte file
// never touches the disk. Rebuilds the full depth-of-book for the requested
// symbols from add / execute / cancel / delete / replace messages and measures
// the same statistics as mercury_stylized_facts, so the two can be compared
// line for line on the research page:
//
//   - 1-minute mid-price returns: kurtosis, Hill tail, return ACF, |r| ACF;
//   - order-sign memory: one sign per aggressive order (fills of one sweep share
//     a timestamp and aggressor side), sign ACF and its power-law exponent;
//   - intraday profile: volume share and mean quoted spread per 30 minutes.
//
// Metaorder impact cannot be measured: ITCH is anonymous, so the child orders
// of one institution cannot be linked. Only aggregated statistics are written
// out; no raw Nasdaq data is redistributed.
//
// ITCH 5.0 layout: every message is a 2-byte big-endian length followed by the
// message; field offsets below follow the Nasdaq TotalView-ITCH 5.0 spec.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <numeric>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr std::uint64_t kNs = 1'000'000'000ULL;
constexpr std::uint64_t kOpen = 34'200 * kNs;  // 09:30 ET
constexpr std::uint64_t kClose = 57'600 * kNs; // 16:00 ET
constexpr std::uint64_t kMinute = 60 * kNs;
constexpr int kBuckets = 13;

inline std::uint64_t be(const unsigned char* p, int n) {
  std::uint64_t v = 0;
  for (int i = 0; i < n; ++i) v = (v << 8) | p[i];
  return v;
}

struct Order {
  int sym;
  char side;
  std::uint32_t price;
  std::uint32_t shares;
};

struct Symbol {
  std::string name;
  std::map<std::uint32_t, std::int64_t, std::greater<>> bids;
  std::map<std::uint32_t, std::int64_t> asks;
  std::vector<double> mids;          // 1-minute samples, 09:30..16:00
  std::vector<double> signs;         // one per aggressive order
  std::uint64_t last_sign_ts = 0;
  int last_sign = 0;
  std::array<double, kBuckets> vol{};
  std::array<double, kBuckets> spread{};
  std::array<double, kBuckets> spread_n{};
  double volume = 0;
  std::uint64_t trades = 0;
  std::uint64_t adds = 0;
  std::uint64_t cancels = 0;

  bool quoted() const { return !bids.empty() && !asks.empty(); }
  double mid() const { return 0.5 * (bids.begin()->first + asks.begin()->first); }
  void level(char side, std::uint32_t px, std::int64_t dq) {
    if (side == 'B') {
      auto& q = bids[px];
      if ((q += dq) <= 0) bids.erase(px);
    } else {
      auto& q = asks[px];
      if ((q += dq) <= 0) asks.erase(px);
    }
  }
};

std::vector<Symbol> syms;
std::array<int, 65536> by_locate;
std::unordered_map<std::uint64_t, Order> orders;
std::uint64_t clock_ns = 0;
std::uint64_t next_minute = kOpen;
std::uint64_t next_second = kOpen;
std::uint64_t messages = 0;

int bucket(std::uint64_t ts) {
  if (ts < kOpen || ts >= kClose) return -1;
  return static_cast<int>((ts - kOpen) * kBuckets / (kClose - kOpen));
}

void advance(std::uint64_t ts) {
  clock_ns = ts;
  while (next_minute <= kClose && clock_ns >= next_minute) {
    for (auto& s : syms) s.mids.push_back(s.quoted() ? s.mid() : (s.mids.empty() ? 0.0 : s.mids.back()));
    next_minute += kMinute;
  }
  while (next_second < kClose && clock_ns >= next_second) {
    const int b = bucket(next_second);
    for (auto& s : syms) {
      if (b >= 0 && s.quoted()) {
        s.spread[b] += (s.asks.begin()->first - static_cast<double>(s.bids.begin()->first)) / 100.0; // cents
        s.spread_n[b] += 1;
      }
    }
    next_second += kNs;
  }
}

/// A fill against a resting order on `resting_side`: the aggressor is the other side.
void trade(Symbol& s, std::uint64_t ts, char resting_side, double shares) {
  const int b = bucket(ts);
  if (b < 0) return; // regular session only
  s.vol[b] += shares;
  s.volume += shares;
  ++s.trades;
  const int sign = resting_side == 'B' ? -1 : 1;
  if (!(ts == s.last_sign_ts && sign == s.last_sign)) s.signs.push_back(sign);
  s.last_sign_ts = ts;
  s.last_sign = sign;
}

void handle(const unsigned char* m, std::size_t len) {
  ++messages;
  const char type = static_cast<char>(m[0]);
  if (len < 11) return;
  const int sym = by_locate[be(m + 1, 2)];
  const std::uint64_t ts = be(m + 5, 6);
  if (type == 'R') {
    std::string name(reinterpret_cast<const char*>(m + 11), 8);
    name.erase(name.find_last_not_of(' ') + 1);
    for (std::size_t i = 0; i < syms.size(); ++i) {
      if (syms[i].name == name) by_locate[be(m + 1, 2)] = static_cast<int>(i);
    }
    return;
  }
  advance(ts);
  if (sym < 0) return;
  Symbol& s = syms[static_cast<std::size_t>(sym)];
  switch (type) {
  case 'A':
  case 'F': {
    const Order o{sym, static_cast<char>(m[19]), static_cast<std::uint32_t>(be(m + 32, 4)),
                  static_cast<std::uint32_t>(be(m + 20, 4))};
    orders[be(m + 11, 8)] = o;
    s.level(o.side, o.price, o.shares);
    ++s.adds;
    break;
  }
  case 'E':
  case 'C': {
    auto it = orders.find(be(m + 11, 8));
    if (it == orders.end()) break;
    const auto q = static_cast<std::uint32_t>(be(m + 19, 4));
    Order& o = it->second;
    s.level(o.side, o.price, -static_cast<std::int64_t>(q));
    if (type == 'E' || m[31] == 'Y') trade(s, ts, o.side, q);
    o.shares -= std::min(o.shares, q);
    if (o.shares == 0) orders.erase(it);
    break;
  }
  case 'X': {
    auto it = orders.find(be(m + 11, 8));
    if (it == orders.end()) break;
    const auto q = std::min(it->second.shares, static_cast<std::uint32_t>(be(m + 19, 4)));
    s.level(it->second.side, it->second.price, -static_cast<std::int64_t>(q));
    it->second.shares -= q;
    ++s.cancels;
    if (it->second.shares == 0) orders.erase(it);
    break;
  }
  case 'D': {
    auto it = orders.find(be(m + 11, 8));
    if (it == orders.end()) break;
    s.level(it->second.side, it->second.price, -static_cast<std::int64_t>(it->second.shares));
    orders.erase(it);
    ++s.cancels;
    break;
  }
  case 'U': {
    auto it = orders.find(be(m + 11, 8));
    if (it == orders.end()) break;
    Order o = it->second;
    s.level(o.side, o.price, -static_cast<std::int64_t>(o.shares));
    orders.erase(it);
    o.shares = static_cast<std::uint32_t>(be(m + 27, 4));
    o.price = static_cast<std::uint32_t>(be(m + 31, 4));
    orders[be(m + 19, 8)] = o;
    s.level(o.side, o.price, o.shares);
    break;
  }
  case 'P': // execution against a non-displayed order; side is the resting order's
    trade(s, ts, static_cast<char>(m[19]), static_cast<double>(be(m + 20, 4)));
    break;
  default:
    break;
  }
}

// ----------------------------------------------------------------- analysis
double mean_of(const std::vector<double>& v) {
  return v.empty() ? 0.0 : std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size());
}
double acf(const std::vector<double>& x, std::size_t lag) {
  if (lag >= x.size()) return 0.0;
  const double m = mean_of(x);
  double num = 0, den = 0;
  for (std::size_t i = 0; i < x.size(); ++i) {
    const double d = x[i] - m;
    den += d * d;
    if (i + lag < x.size()) num += d * (x[i + lag] - m);
  }
  return den > 0 ? num / den : 0.0;
}
std::vector<std::uint64_t> log_lags(std::uint64_t lo, std::uint64_t hi, int per_decade) {
  std::vector<std::uint64_t> lags;
  const double step = std::pow(10.0, 1.0 / per_decade);
  for (double l = static_cast<double>(lo); l <= static_cast<double>(hi) * 1.0001; l *= step) {
    const auto lag = static_cast<std::uint64_t>(std::llround(l));
    if (lags.empty() || lags.back() != lag) lags.push_back(lag);
  }
  return lags;
}
double loglog_slope(const std::vector<double>& x, const std::vector<double>& y) {
  std::vector<double> lx, ly;
  for (std::size_t i = 0; i < x.size(); ++i)
    if (x[i] > 0 && y[i] > 0) { lx.push_back(std::log(x[i])); ly.push_back(std::log(y[i])); }
  if (lx.size() < 2) return 0.0;
  const double mx = mean_of(lx), my = mean_of(ly);
  double sxy = 0, sxx = 0;
  for (std::size_t i = 0; i < lx.size(); ++i) { sxy += (lx[i] - mx) * (ly[i] - my); sxx += (lx[i] - mx) * (lx[i] - mx); }
  return sxx > 0 ? sxy / sxx : 0.0;
}
void print_array(const char* name, const std::vector<double>& v, bool comma = true) {
  std::printf("\"%s\":[", name);
  for (std::size_t i = 0; i < v.size(); ++i) std::printf("%s%.6g", i ? "," : "", v[i]);
  std::printf("]%s", comma ? "," : "");
}
template <typename T> void print_lags(const char* name, const std::vector<T>& v) {
  std::printf("\"%s\":[", name);
  for (std::size_t i = 0; i < v.size(); ++i) std::printf("%s%llu", i ? "," : "", static_cast<unsigned long long>(v[i]));
  std::printf("],");
}

} // namespace

int main(int argc, char** argv) {
  by_locate.fill(-1);
  for (int i = 1; i < argc; ++i) syms.push_back(Symbol{argv[i], {}, {}, {}, {}, 0, 0, {}, {}, {}, 0, 0, 0, 0});
  orders.reserve(1 << 20);

  std::vector<unsigned char> buf(1 << 20);
  std::size_t have = 0;
  std::uint64_t bytes = 0;
  for (;;) {
    const std::size_t got = std::fread(buf.data() + have, 1, buf.size() - have, stdin);
    if (got == 0 && have == 0) break;
    have += got;
    bytes += got;
    std::size_t pos = 0;
    while (pos + 2 <= have) {
      const std::size_t len = be(buf.data() + pos, 2);
      if (pos + 2 + len > have) break;
      handle(buf.data() + pos + 2, len);
      pos += 2 + len;
    }
    std::memmove(buf.data(), buf.data() + pos, have - pos);
    have -= pos;
    if (got == 0) break;
    if ((bytes >> 30) != ((bytes - got) >> 30)) {
      std::fprintf(stderr, "%5.1f GB  %llu msgs  clock %02llu:%02llu\n", bytes / 1e9,
                   static_cast<unsigned long long>(messages), static_cast<unsigned long long>(clock_ns / kNs / 3600),
                   static_cast<unsigned long long>(clock_ns / kNs / 60 % 60));
    }
  }

  // ---- per-symbol and pooled statistics
  const auto sign_lags = log_lags(1, 3000, 8);
  const auto abs_lags = log_lags(1, 120, 8);
  std::vector<double> pooled_z;
  std::printf("{\"source\":\"Nasdaq TotalView-ITCH 5.0, 2019-12-30, regular session\",\"messages\":%llu,\"symbols\":[\n",
              static_cast<unsigned long long>(messages));
  for (std::size_t k = 0; k < syms.size(); ++k) {
    Symbol& s = syms[k];
    std::vector<double> r;
    for (std::size_t i = 1; i < s.mids.size(); ++i)
      if (s.mids[i] > 0 && s.mids[i - 1] > 0) r.push_back(std::log(s.mids[i] / s.mids[i - 1]));
    const double m = mean_of(r);
    double m2 = 0, m4 = 0;
    for (double x : r) { const double d = x - m; m2 += d * d; m4 += d * d * d * d; }
    m2 /= std::max<std::size_t>(1, r.size());
    m4 /= std::max<std::size_t>(1, r.size());
    const double sd = std::sqrt(m2);
    for (double x : r) if (sd > 0) pooled_z.push_back((x - m) / sd);
    std::vector<double> absr(r.size());
    std::transform(r.begin(), r.end(), absr.begin(), [](double x) { return std::fabs(x); });
    std::vector<double> racf, aacf, sacf;
    for (std::size_t l = 1; l <= 20; ++l) racf.push_back(acf(r, l));
    for (auto l : abs_lags) aacf.push_back(acf(absr, l));
    for (auto l : sign_lags) sacf.push_back(acf(s.signs, l));
    std::vector<double> lx, ly;
    for (std::size_t i = 0; i < sign_lags.size(); ++i)
      if (sign_lags[i] >= 10 && sign_lags[i] <= 1000) { lx.push_back(static_cast<double>(sign_lags[i])); ly.push_back(sacf[i]); }
    const double tv = std::accumulate(s.vol.begin(), s.vol.end(), 0.0);
    std::vector<double> vs, sp;
    for (int b = 0; b < kBuckets; ++b) {
      vs.push_back(tv > 0 ? s.vol[b] / tv : 0);
      sp.push_back(s.spread_n[b] > 0 ? s.spread[b] / s.spread_n[b] : 0);
    }
    std::printf("%s{\"symbol\":\"%s\",\"returns\":%zu,\"trades\":%llu,\"aggressive_orders\":%zu,\"volume\":%.0f,"
                "\"adds\":%llu,\"cancels\":%llu,\"excess_kurtosis\":%.4f,\"return_sd\":%.6g,",
                k ? ",\n" : "", s.name.c_str(), r.size(), static_cast<unsigned long long>(s.trades), s.signs.size(),
                s.volume, static_cast<unsigned long long>(s.adds), static_cast<unsigned long long>(s.cancels),
                m2 > 0 ? m4 / (m2 * m2) - 3.0 : 0.0, sd);
    std::printf("\"sign_acf_gamma\":%.4f,", -loglog_slope(lx, ly));
    print_array("return_acf", racf);
    print_lags("abs_acf_lags", abs_lags);
    print_array("abs_acf", aacf);
    print_lags("sign_acf_lags", sign_lags);
    print_array("sign_acf", sacf);
    print_array("intraday_volume_share", vs);
    print_array("intraday_spread_cents", sp, false);
    std::printf("}");
  }
  // pooled standardized returns: tail and histogram
  std::vector<double> az(pooled_z.size());
  std::transform(pooled_z.begin(), pooled_z.end(), az.begin(), [](double x) { return std::fabs(x); });
  std::sort(az.begin(), az.end(), std::greater<>());
  double hill = 0, kurt = 0;
  const std::size_t kk = std::max<std::size_t>(10, az.size() / 40);
  if (az.size() > kk) for (std::size_t i = 0; i < kk; ++i) hill += std::log(az[i] / az[kk]);
  for (double z : pooled_z) kurt += z * z * z * z;
  kurt = pooled_z.empty() ? 0 : kurt / static_cast<double>(pooled_z.size()) - 3.0;
  constexpr int kBins = 41;
  constexpr double kLo = -8, kHi = 8, kW = (kHi - kLo) / kBins;
  std::vector<double> edges, dens(kBins, 0.0);
  for (int b = 0; b <= kBins; ++b) edges.push_back(kLo + kW * b);
  for (double z : pooled_z) {
    const int b = static_cast<int>(std::floor((z - kLo) / kW));
    if (b >= 0 && b < kBins) dens[static_cast<std::size_t>(b)] += 1;
  }
  for (double& d : dens) d /= static_cast<double>(std::max<std::size_t>(1, pooled_z.size())) * kW;
  std::printf("\n],\"pooled\":{\"returns\":%zu,\"excess_kurtosis\":%.4f,\"tail_exponent\":%.4f,", pooled_z.size(), kurt,
              hill > 0 ? static_cast<double>(kk) / hill : 0.0);
  print_array("hist_edges", edges);
  print_array("hist_density", dens, false);
  std::printf("}}\n");
  std::fprintf(stderr, "done: %llu messages, %.2f GB\n", static_cast<unsigned long long>(messages), bytes / 1e9);
  return 0;
}
