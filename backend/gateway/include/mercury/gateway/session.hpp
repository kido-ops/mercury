#ifndef MERCURY_GATEWAY_SESSION_HPP
#define MERCURY_GATEWAY_SESSION_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <system_error>

#include "mercury/gateway/asio.hpp"
#include "mercury/gateway/order_entry_service.hpp"
#include "mercury/gateway/server_config.hpp"
#include "mercury/gateway/wire.hpp"

namespace mercury::gateway {

// One connected client.
//
// Ownership / lifetime: heap-allocated (std::make_shared) and owned by its own
// outstanding asynchronous handlers. Every handler captures
// `self = shared_from_this()`, so the Session lives exactly as long as an async
// operation is in flight against it. When a handler takes an error / close path
// and does not re-arm, the last shared_ptr drops and ~Session closes the
// socket. TcpServer keeps only a weak_ptr.
//
// Threading: the owning io_context is run by exactly one thread, so there is no
// strand and no locking. Matching stays serialized - apply() runs to
// completion before the next handler on any connection.
//
// Exception policy: no exception escapes a completion handler. Expected,
// per-command domain errors become a business REJECT frame and the connection
// stays open. std::bad_alloc and anything else unexpected are logged and close
// the connection - they are never turned into an ordinary client-input error.
class Session : public std::enable_shared_from_this<Session> {
public:
  Session(net::ip::tcp::socket socket, OrderEntryService& service, const ServerConfig& config,
          std::uint64_t id);

  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;
  Session(Session&&) = delete;
  Session& operator=(Session&&) = delete;
  ~Session();

  void start();
  void stop() noexcept; // graceful shutdown, initiated by TcpServer

  [[nodiscard]] std::uint64_t id() const noexcept { return id_; }

private:
  void arm_read();
  // The two Asio completion handlers are noexcept: nothing may unwind through
  // io_context::run(). Each contains every throwing path internally.
  void on_read(const std::error_code& ec, std::size_t n) noexcept;
  void on_write(const std::error_code& ec, std::size_t n) noexcept;
  void handle_input(std::size_t n); // may throw; on_read contains it
  void process_frame(const wire::InboundFrame& frame);
  void enqueue(std::string bytes);
  void begin_write();
  void close() noexcept;

  net::ip::tcp::socket socket_;
  OrderEntryService& service_;
  const ServerConfig& config_;
  const std::uint64_t id_;

  std::array<char, 4096> readbuf_{};
  // Received-but-unframed bytes. extract_frames() drains every complete frame on
  // each pass, so what stays here is at most one partial trailing frame -
  // strictly less than wire::kMaxInboundFrameSize (37) once a well-formed header
  // has been seen. Overall memory stays bounded by this, the fixed read buffer,
  // the write-queue cap and the session cap.
  std::string inbuf_;
  std::deque<std::string> write_queue_;
  std::size_t write_queue_bytes_ = 0;
  bool writing_ = false;
  bool close_after_flush_ = false;
  bool closed_ = false;
};

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_SESSION_HPP
