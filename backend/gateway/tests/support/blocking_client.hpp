#ifndef MERCURY_GATEWAY_TESTS_SUPPORT_BLOCKING_CLIENT_HPP
#define MERCURY_GATEWAY_TESTS_SUPPORT_BLOCKING_CLIENT_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "mercury/gateway/asio.hpp"
#include "support/binary_protocol.hpp"

namespace mercury::gateway::test_support {

// A synchronous TCP client for the loopback tests. It has its OWN io_context
// (never run()): blocking calls drive it directly. Because each request/response
// is a round trip the test thread blocks on, no sleeps are needed to synchronise
// with the single-threaded server, and the server stays genuinely serialized.
//
// Frames are built and parsed here via support/binary_protocol.hpp, which does
// not touch the production codec - so these tests are an independent check of
// the wire format, not a tautology against wire.cpp.
class BlockingClient {
public:
  explicit BlockingClient(std::uint16_t port) : socket_{io_} {
    const net::ip::tcp::endpoint endpoint{net::ip::make_address_v4("127.0.0.1"), port};
    socket_.connect(endpoint);
  }

  // --- sending -------------------------------------------------------------

  // Raw bytes, one write. Use for pre-built frame strings and malformed input.
  void send(std::string_view bytes) {
    net::write(socket_, net::buffer(bytes.data(), bytes.size()));
  }

  // Raw bytes, one byte per write_some() call - exercises fragmented reads on
  // the server. Still no sleeps.
  void send_fragmented(std::string_view bytes) {
    for (const char byte : bytes) {
      net::write(socket_, net::buffer(&byte, 1));
    }
  }

  void send_frame(std::uint8_t type, std::uint32_t correlation_id, std::string_view payload) {
    send(proto::frame(type, correlation_id, payload));
  }

  void send_frame_fragmented(std::uint8_t type, std::uint32_t correlation_id,
                             std::string_view payload) {
    send_fragmented(proto::frame(type, correlation_id, payload));
  }

  // --- receiving ---------------------------------------------------------

  // Read exactly one frame: 12-byte header, then payload_len bytes. Throws
  // std::system_error on EOF / reset.
  proto::ParsedFrame read_frame() {
    const std::string header = read_exact(proto::kHeaderSize);
    const auto* raw = reinterpret_cast<const unsigned char*>(header.data());

    proto::ParsedFrame frame;
    frame.version = raw[0];
    frame.msg_type = raw[1];
    frame.flags = proto::get_be16(raw + 2);
    frame.payload_len = proto::get_be32(raw + 4);
    frame.correlation_id = proto::get_be32(raw + 8);

    frame.payload = read_exact(frame.payload_len);
    return frame;
  }

  // Read frames until (and including) the terminal ACK / REJECT. Any EXECUTION
  // frames come first, in order. Every frame must carry `correlation_id`.
  std::vector<proto::ParsedFrame> read_exchange(std::uint32_t correlation_id) {
    std::vector<proto::ParsedFrame> frames;
    for (;;) {
      proto::ParsedFrame frame = read_frame();
      const bool terminal = frame.is_terminal();
      const std::uint32_t got = frame.correlation_id;
      frames.push_back(std::move(frame));
      if (got != correlation_id) {
        // Surface the mismatch to the test as an empty-ish result it can assert
        // on; in practice the serialized server never interleaves.
        return frames;
      }
      if (terminal) {
        return frames;
      }
    }
  }

  // Blocks until one more byte arrives or the peer half-closes. Returns true iff
  // the peer has closed with nothing left to read. Call this ONLY where the
  // server is expected to close (after a protocol reject, on shutdown, on a
  // backpressure disconnect) - it is not an "is the connection still open?"
  // probe. "Still open" is proven instead by a following request/response round
  // trip that succeeds.
  bool at_eof() {
    if (!leftover_.empty()) {
      return false;
    }
    std::error_code ec;
    char probe = 0;
    const std::size_t n = socket_.read_some(net::buffer(&probe, 1), ec);
    if (n > 0) {
      leftover_.push_back(probe);
      return false;
    }
    return ec == net::error::eof || ec == net::error::connection_reset;
  }

  void close() {
    std::error_code ignored;
    socket_.shutdown(net::ip::tcp::socket::shutdown_both, ignored);
    socket_.close(ignored);
  }

private:
  // Read exactly `n` bytes, draining any byte a prior at_eof() probe stashed.
  std::string read_exact(std::size_t n) {
    std::string out;
    if (!leftover_.empty()) {
      const std::size_t take = std::min(n, leftover_.size());
      out.assign(leftover_, 0, take);
      leftover_.erase(0, take);
    }
    if (out.size() < n) {
      const std::size_t remaining = n - out.size();
      std::string rest(remaining, '\0');
      net::read(socket_, net::buffer(rest.data(), rest.size()));
      out += rest;
    }
    return out;
  }

  net::io_context io_;
  net::ip::tcp::socket socket_;
  std::string leftover_;
};

} // namespace mercury::gateway::test_support

#endif // MERCURY_GATEWAY_TESTS_SUPPORT_BLOCKING_CLIENT_HPP
