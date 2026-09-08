// mercury_server - Phase 3A TCP order-entry gateway executable.
//
// Wires one MatchingEngine to one TcpServer over a single-threaded io_context
// and speaks the temporary Phase-3A line protocol (see
// docs/decisions/0010-tcp-order-entry-gateway.md and backend/gateway/README.md).

#include <charconv>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <system_error>

#include "mercury/gateway/asio.hpp"
#include "mercury/gateway/order_entry_service.hpp"
#include "mercury/gateway/server_config.hpp"
#include "mercury/gateway/tcp_server.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/types.hpp"

namespace {

using mercury::gateway::ServerConfig;

void print_usage(const char* argv0) {
  std::fprintf(stderr,
               "usage: %s [--port N] [--bind ADDR] [--instrument N] [--max-line N]\n"
               "          [--max-queue N] [--max-sessions N] [--quiet]\n"
               "\n"
               "Speaks the Phase 3A temporary line-oriented order-entry protocol:\n"
               "  NEW <id> <BUY|SELL> <price> <qty>\n"
               "  CANCEL <id>\n"
               "  REPLACE <id> <price> <qty>\n"
               "Responses: FILL / OK / ERR lines, each '\\n'-terminated.\n",
               argv0);
}

bool parse_u64(const char* arg, std::uint64_t& out) {
  if (arg == nullptr || *arg == '\0') {
    return false;
  }
  const char* const last = arg + std::char_traits<char>::length(arg);
  const std::from_chars_result result = std::from_chars(arg, last, out);
  return result.ec == std::errc{} && result.ptr == last;
}

// Returns false on any usage error (caller prints usage and exits non-zero).
bool parse_args(int argc, char** argv, ServerConfig& config) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    const bool has_value = (i + 1) < argc;
    std::uint64_t value = 0;

    if (arg == "--port") {
      if (!has_value || !parse_u64(argv[++i], value) || value > 0xFFFFU) {
        return false;
      }
      config.port = static_cast<std::uint16_t>(value);
    } else if (arg == "--bind") {
      if (!has_value) {
        return false;
      }
      config.bind_address = argv[++i];
    } else if (arg == "--instrument") {
      if (!has_value || !parse_u64(argv[++i], value) || value == 0 || value > 0xFFFFFFFFU) {
        return false;
      }
      config.instrument = static_cast<std::uint32_t>(value);
    } else if (arg == "--max-line") {
      if (!has_value || !parse_u64(argv[++i], value) || value < 16) {
        return false;
      }
      config.max_line_bytes = static_cast<std::size_t>(value);
    } else if (arg == "--max-queue") {
      if (!has_value || !parse_u64(argv[++i], value) || value < 64) {
        return false;
      }
      config.max_write_queue_bytes = static_cast<std::size_t>(value);
    } else if (arg == "--max-sessions") {
      if (!has_value || !parse_u64(argv[++i], value) || value == 0) {
        return false;
      }
      config.max_sessions = static_cast<std::size_t>(value);
    } else if (arg == "--quiet") {
      config.verbose = false;
    } else {
      return false; // includes --help / -h / anything unrecognised
    }
  }
  return true;
}

} // namespace

int main(int argc, char** argv) {
  namespace net = mercury::gateway::net;

  ServerConfig config;
  config.verbose = true;
  if (!parse_args(argc, argv, config)) {
    print_usage(argv[0]);
    return 2;
  }

  try {
    // Declaration order IS the lifetime contract: io_context is destroyed last;
    // the engine and the service outlive every session; the server is torn down
    // before them.
    net::io_context io;
    mercury::MatchingEngine engine{mercury::InstrumentId{config.instrument}};
    mercury::gateway::OrderEntryService service{engine};
    mercury::gateway::TcpServer server{io, service, config};
    server.start();

    net::signal_set signals{io, SIGINT, SIGTERM};
    signals.async_wait([&server](const std::error_code&, int /*signo*/) { server.stop(); });

    std::fprintf(stderr, "[mercury.gateway] listening on %s:%u  instrument=%u\n",
                 config.bind_address.c_str(), server.local_port(), config.instrument);

    io.run();
    std::fputs("[mercury.gateway] stopped\n", stderr);
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "[mercury.gateway] fatal: %s\n", e.what());
    return 1;
  }
}
