#ifndef MERCURY_GATEWAY_SERVER_CONFIG_HPP
#define MERCURY_GATEWAY_SERVER_CONFIG_HPP

#include <cstddef>
#include <cstdint>
#include <string>

namespace mercury::gateway {

// Static configuration for a TcpServer / its Sessions. Plain value type, copied
// into TcpServer and referenced by each Session. All defensive bounds live
// here so the limits are visible in one place.
struct ServerConfig {
  std::string bind_address = "127.0.0.1";
  std::uint16_t port = 0; // 0 => OS-assigned ephemeral port (used by tests)
  std::uint32_t instrument = 1;

  // Per-connection inbound framing is bounded by a compile-time constant, not a
  // config field: a complete frame is at most wire::kMaxInboundFrameSize (37)
  // bytes, and inbuf_ never holds more than one partial trailing frame. A client
  // cannot force unbounded accumulation.

  // Cap on a single connection's queued (not-yet-written) response bytes. A
  // client that stops reading its socket is closed rather than buffered without
  // limit.
  std::size_t max_write_queue_bytes = 1U << 20; // 1 MiB

  // Cap on concurrently connected sessions. Further connections are answered
  // with `ERR too_many_sessions` and closed.
  std::size_t max_sessions = 256;

  bool verbose = false; // main() enables this; tests leave it off
};

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_SERVER_CONFIG_HPP
