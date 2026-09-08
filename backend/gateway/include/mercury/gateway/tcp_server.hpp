#ifndef MERCURY_GATEWAY_TCP_SERVER_HPP
#define MERCURY_GATEWAY_TCP_SERVER_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <system_error>
#include <vector>

#include "mercury/gateway/asio.hpp"
#include "mercury/gateway/order_entry_service.hpp"
#include "mercury/gateway/server_config.hpp"

namespace mercury::gateway {

class Session;

// Accepts TCP connections and tracks the live sessions.
//
// The session registry holds weak_ptrs: a closed session frees itself, and the
// registry is pruned (expired entries erased) on every accept and on shutdown,
// so it cannot grow without bound however many clients connect and leave.
//
// Ownership / lifetime: constructed and destroyed by whatever owns the
// io_context (main(), or a test fixture), strictly outside io_context::run().
// The accept handler captures a bare `this`, which is safe precisely because
// the server outlives the run loop. io_context, the engine and the service are
// all borrowed and must outlive the server.
class TcpServer {
public:
  TcpServer(net::io_context& io, OrderEntryService& service, ServerConfig config);

  TcpServer(const TcpServer&) = delete;
  TcpServer& operator=(const TcpServer&) = delete;
  TcpServer(TcpServer&&) = delete;
  TcpServer& operator=(TcpServer&&) = delete;
  ~TcpServer() = default;

  void start();         // open / bind / listen / arm accept; throws on bind failure
  void stop() noexcept; // stop accepting and close every live session

  [[nodiscard]] std::uint16_t local_port() const; // the actually-bound port
  [[nodiscard]] std::size_t live_session_count(); // prunes, then counts

private:
  void arm_accept();
  void on_accept(const std::error_code& ec, net::ip::tcp::socket socket);
  void prune();

  OrderEntryService& service_;
  ServerConfig config_;
  net::ip::tcp::acceptor acceptor_; // holds the io_context's executor
  std::vector<std::weak_ptr<Session>> sessions_;
  std::uint64_t next_session_id_ = 1;
  bool stopped_ = false;
};

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_TCP_SERVER_HPP
