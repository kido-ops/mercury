#ifndef MERCURY_GATEWAY_TESTS_SUPPORT_BLOCKING_CLIENT_HPP
#define MERCURY_GATEWAY_TESTS_SUPPORT_BLOCKING_CLIENT_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "mercury/gateway/asio.hpp"

namespace mercury::gateway::test_support {

// A synchronous TCP client for the loopback tests. It has its OWN io_context
// (never run()): blocking calls drive it directly. Because each request/response
// is a round trip the test thread blocks on, no sleeps are needed to synchronise
// with the single-threaded server, and the server stays genuinely serialized.
class BlockingClient {
public:
  explicit BlockingClient(std::uint16_t port) : socket_{io_} {
    const net::ip::tcp::endpoint endpoint{net::ip::make_address_v4("127.0.0.1"), port};
    socket_.connect(endpoint);
  }

  void send(std::string_view bytes) {
    net::write(socket_, net::buffer(bytes.data(), bytes.size()));
  }

  // Write `bytes` one byte per write_some() call, to exercise fragmented reads
  // on the server side. Still no sleeps.
  void send_fragmented(std::string_view bytes) {
    for (const char c : bytes) {
      net::write(socket_, net::buffer(&c, 1));
    }
  }

  // Read through the next '\n'; returns the line without its trailing "\r?\n".
  std::string read_line() {
    const std::size_t n = net::read_until(socket_, net::dynamic_buffer(inbuf_), '\n');
    std::string line = inbuf_.substr(0, n);
    inbuf_.erase(0, n);
    if (!line.empty() && line.back() == '\n') {
      line.pop_back();
    }
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    return line;
  }

  std::vector<std::string> read_lines(std::size_t count) {
    std::vector<std::string> lines;
    lines.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
      lines.push_back(read_line());
    }
    return lines;
  }

  // True if the peer has half-closed and there is no buffered data left.
  bool at_eof() {
    if (!inbuf_.empty()) {
      return false;
    }
    std::error_code ec;
    char probe = 0;
    const std::size_t n = socket_.read_some(net::buffer(&probe, 1), ec);
    if (n > 0) {
      inbuf_.push_back(probe);
      return false;
    }
    return ec == net::error::eof;
  }

  void close() {
    std::error_code ignored;
    socket_.shutdown(net::ip::tcp::socket::shutdown_both, ignored);
    socket_.close(ignored);
  }

private:
  net::io_context io_;
  net::ip::tcp::socket socket_;
  std::string inbuf_;
};

} // namespace mercury::gateway::test_support

#endif // MERCURY_GATEWAY_TESTS_SUPPORT_BLOCKING_CLIENT_HPP
