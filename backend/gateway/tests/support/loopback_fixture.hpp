#ifndef MERCURY_GATEWAY_TESTS_SUPPORT_LOOPBACK_FIXTURE_HPP
#define MERCURY_GATEWAY_TESTS_SUPPORT_LOOPBACK_FIXTURE_HPP

#include <cstdint>
#include <thread>

#include "mercury/gateway/asio.hpp"
#include "mercury/gateway/order_entry_service.hpp"
#include "mercury/gateway/server_config.hpp"
#include "mercury/gateway/tcp_server.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/types.hpp"

namespace mercury::gateway::test_support {

// A running server on an ephemeral 127.0.0.1 port.
//
// The server's io_context is run by ONE background thread (the server itself is
// therefore still single-threaded / serialized). The test thread acts only as a
// blocking client. Inspect engine() ONLY after stop() has joined that thread -
// there is then no concurrent access.
class LoopbackServer {
public:
  explicit LoopbackServer(const ServerConfig& config = default_config())
      : engine_{InstrumentId{config.instrument}}, service_{engine_},
        server_{io_, service_, config} {
    server_.start();
    port_ = server_.local_port();
    io_thread_ = std::thread([this] { io_.run(); });
  }

  LoopbackServer(const LoopbackServer&) = delete;
  LoopbackServer& operator=(const LoopbackServer&) = delete;

  ~LoopbackServer() { stop(); }

  // Post the shutdown onto the io thread (TcpServer state is only safe to touch
  // there), then join. After this returns the io thread is gone.
  void stop() {
    if (stopped_) {
      return;
    }
    stopped_ = true;
    net::post(io_, [this] { server_.stop(); });
    if (io_thread_.joinable()) {
      io_thread_.join();
    }
  }

  [[nodiscard]] std::uint16_t port() const { return port_; }

  // Safe to call only after stop().
  [[nodiscard]] MatchingEngine& engine() { return engine_; }

private:
  static ServerConfig default_config() {
    ServerConfig config;
    config.port = 0;
    config.verbose = false;
    return config;
  }

  net::io_context io_;
  MatchingEngine engine_;
  OrderEntryService service_;
  TcpServer server_;
  std::uint16_t port_ = 0;
  std::thread io_thread_;
  bool stopped_ = false;
};

} // namespace mercury::gateway::test_support

#endif // MERCURY_GATEWAY_TESTS_SUPPORT_LOOPBACK_FIXTURE_HPP
