#ifndef MERCURY_GATEWAY_TESTS_SUPPORT_BINARY_PROTOCOL_HPP
#define MERCURY_GATEWAY_TESTS_SUPPORT_BINARY_PROTOCOL_HPP

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

// A hand-rolled, dependency-free view of the v1 binary order-entry protocol for
// the gateway loopback tests.
//
// Deliberately does NOT include mercury/gateway/wire.hpp: building and parsing
// frames here, independently of the production codec, makes server_loopback_test
// a genuine cross-implementation check - the same role tools/mercury_client.py
// plays for Python. Every value below is a literal from
// docs/decisions/0011-binary-order-entry-protocol.md.

namespace mercury::gateway::test_support::proto {

inline constexpr std::uint8_t kVersion = 0x01;
inline constexpr std::size_t kHeaderSize = 12;

// message type codes
inline constexpr std::uint8_t kTypeNew = 0x01;
inline constexpr std::uint8_t kTypeCancel = 0x02;
inline constexpr std::uint8_t kTypeReplace = 0x03;
inline constexpr std::uint8_t kTypeExecution = 0x11;
inline constexpr std::uint8_t kTypeAck = 0x12;
inline constexpr std::uint8_t kTypeReject = 0x13;

// exact payload sizes
inline constexpr std::uint32_t kNewPayloadLen = 25;
inline constexpr std::uint32_t kCancelPayloadLen = 8;
inline constexpr std::uint32_t kReplacePayloadLen = 24;

// ACK status codes
inline constexpr std::uint8_t kStatusRested = 0x00;
inline constexpr std::uint8_t kStatusPartiallyFilled = 0x01;
inline constexpr std::uint8_t kStatusFilled = 0x02;
inline constexpr std::uint8_t kStatusCancelled = 0x03;
inline constexpr std::uint8_t kStatusNotFound = 0x04;

// REJECT category
inline constexpr std::uint8_t kCategoryBusiness = 0x00;
inline constexpr std::uint8_t kCategoryProtocol = 0x01;

// REJECT reason codes
inline constexpr std::uint8_t kReasonInvalidOrder = 0x01;
inline constexpr std::uint8_t kReasonDuplicateId = 0x02;
inline constexpr std::uint8_t kReasonEngineRejected = 0x03;
inline constexpr std::uint8_t kReasonUnsupportedVersion = 0x40;
inline constexpr std::uint8_t kReasonUnknownMsgType = 0x41;
inline constexpr std::uint8_t kReasonBadPayloadLength = 0x42;
inline constexpr std::uint8_t kReasonFrameTooLarge = 0x43;
inline constexpr std::uint8_t kReasonMalformedEnum = 0x44;
inline constexpr std::uint8_t kReasonBadFlags = 0x45;

// side byte
inline constexpr std::uint8_t kSideBuy = 0x00;
inline constexpr std::uint8_t kSideSell = 0x01;

// --- big-endian append / read helpers ------------------------------------

inline void put_be16(std::string& out, std::uint16_t value) {
  out.push_back(static_cast<char>((value >> 8) & 0xFFU));
  out.push_back(static_cast<char>(value & 0xFFU));
}

inline void put_be32(std::string& out, std::uint32_t value) {
  out.push_back(static_cast<char>((value >> 24) & 0xFFU));
  out.push_back(static_cast<char>((value >> 16) & 0xFFU));
  out.push_back(static_cast<char>((value >> 8) & 0xFFU));
  out.push_back(static_cast<char>(value & 0xFFU));
}

inline void put_be64(std::string& out, std::uint64_t value) {
  for (int shift = 56; shift >= 0; shift -= 8) {
    out.push_back(static_cast<char>((value >> shift) & 0xFFU));
  }
}

inline void put_be64_signed(std::string& out, std::int64_t value) {
  put_be64(out, static_cast<std::uint64_t>(value));
}

inline std::uint16_t get_be16(const unsigned char* src) {
  return static_cast<std::uint16_t>((static_cast<unsigned>(src[0]) << 8) |
                                    static_cast<unsigned>(src[1]));
}

inline std::uint32_t get_be32(const unsigned char* src) {
  return (static_cast<std::uint32_t>(src[0]) << 24) | (static_cast<std::uint32_t>(src[1]) << 16) |
         (static_cast<std::uint32_t>(src[2]) << 8) | static_cast<std::uint32_t>(src[3]);
}

inline std::uint64_t get_be64(const unsigned char* src) {
  std::uint64_t value = 0;
  for (int i = 0; i < 8; ++i) {
    value = (value << 8) | static_cast<std::uint64_t>(src[i]);
  }
  return value;
}

inline std::int64_t get_be64_signed(const unsigned char* src) {
  const std::uint64_t bits = get_be64(src);
  constexpr std::uint64_t sign = std::uint64_t{1} << 63;
  if (bits < sign) {
    return static_cast<std::int64_t>(bits);
  }
  return static_cast<std::int64_t>(bits - sign) + std::numeric_limits<std::int64_t>::min();
}

// --- frame + payload builders ------------------------------------------

// Header + payload, payload_len taken from `payload.size()`.
inline std::string frame(std::uint8_t type, std::uint32_t correlation_id, std::string_view payload,
                         std::uint8_t version = kVersion, std::uint16_t flags = 0) {
  std::string out;
  out.push_back(static_cast<char>(version));
  out.push_back(static_cast<char>(type));
  put_be16(out, flags);
  put_be32(out, static_cast<std::uint32_t>(payload.size()));
  put_be32(out, correlation_id);
  out.append(payload);
  return out;
}

// Header carrying an arbitrary declared payload_len while sending `payload`
// verbatim - for bad-length and oversized-declaration tests.
inline std::string frame_declared_len(std::uint8_t type, std::uint32_t correlation_id,
                                      std::uint32_t declared_len, std::string_view payload,
                                      std::uint8_t version = kVersion, std::uint16_t flags = 0) {
  std::string out;
  out.push_back(static_cast<char>(version));
  out.push_back(static_cast<char>(type));
  put_be16(out, flags);
  put_be32(out, declared_len);
  put_be32(out, correlation_id);
  out.append(payload);
  return out;
}

inline std::string new_payload(std::uint64_t order_id, std::int64_t price, std::int64_t quantity,
                               std::uint8_t side) {
  std::string payload;
  put_be64(payload, order_id);
  put_be64_signed(payload, price);
  put_be64_signed(payload, quantity);
  payload.push_back(static_cast<char>(side));
  return payload;
}

inline std::string cancel_payload(std::uint64_t order_id) {
  std::string payload;
  put_be64(payload, order_id);
  return payload;
}

inline std::string replace_payload(std::uint64_t order_id, std::int64_t price,
                                   std::int64_t quantity) {
  std::string payload;
  put_be64(payload, order_id);
  put_be64_signed(payload, price);
  put_be64_signed(payload, quantity);
  return payload;
}

// --- parsed frame -----------------------------------------------------

struct ParsedFrame {
  std::uint8_t version = 0;
  std::uint8_t msg_type = 0;
  std::uint16_t flags = 0;
  std::uint32_t payload_len = 0;
  std::uint32_t correlation_id = 0;
  std::string payload;

  [[nodiscard]] bool is_terminal() const noexcept {
    return msg_type == kTypeAck || msg_type == kTypeReject;
  }

  // Field accessors for the payloads this test suite inspects.
  [[nodiscard]] std::uint64_t ack_order_id() const {
    return get_be64(reinterpret_cast<const unsigned char*>(payload.data()));
  }
  [[nodiscard]] std::uint8_t ack_status() const { return static_cast<std::uint8_t>(payload[8]); }
  [[nodiscard]] std::int64_t ack_filled_qty() const {
    return get_be64_signed(reinterpret_cast<const unsigned char*>(payload.data()) + 9);
  }
  [[nodiscard]] std::int64_t ack_resting_qty() const {
    return get_be64_signed(reinterpret_cast<const unsigned char*>(payload.data()) + 17);
  }
  [[nodiscard]] std::uint8_t reject_reason() const { return static_cast<std::uint8_t>(payload[8]); }
  [[nodiscard]] std::uint8_t reject_category() const {
    return static_cast<std::uint8_t>(payload[9]);
  }
  [[nodiscard]] std::uint64_t exec_maker_id() const {
    return get_be64(reinterpret_cast<const unsigned char*>(payload.data()));
  }
  [[nodiscard]] std::uint64_t exec_taker_id() const {
    return get_be64(reinterpret_cast<const unsigned char*>(payload.data()) + 8);
  }
  [[nodiscard]] std::int64_t exec_price() const {
    return get_be64_signed(reinterpret_cast<const unsigned char*>(payload.data()) + 16);
  }
  [[nodiscard]] std::int64_t exec_quantity() const {
    return get_be64_signed(reinterpret_cast<const unsigned char*>(payload.data()) + 24);
  }
  [[nodiscard]] std::uint8_t exec_aggressor_side() const {
    return static_cast<std::uint8_t>(payload[32]);
  }
};

} // namespace mercury::gateway::test_support::proto

#endif // MERCURY_GATEWAY_TESTS_SUPPORT_BINARY_PROTOCOL_HPP
