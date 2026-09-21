#ifndef MERCURY_GATEWAY_WIRE_HPP
#define MERCURY_GATEWAY_WIRE_HPP

#include <climits>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "mercury/gateway/command.hpp"
#include "mercury/gateway/response.hpp"

// Phase 3B compact binary order-entry protocol, version 1.
//
// Standard library only: no Asio, no sockets. This module is the whole wire
// format. It replaces the throwaway Phase 3A text codec (command_parser +
// framing + text response serializer). See
// docs/decisions/0011-binary-order-entry-protocol.md for the byte-level spec.
//
// Frame  = 12-byte header + payload.
// Header = version:u8 | msg_type:u8 | flags:u16 | payload_len:u32 |
//          correlation_id:u32, every multi-byte field big-endian.
//
// A signed i64 field is a 64-bit two's-complement bit pattern transmitted
// big-endian and decoded by portable arithmetic (get_i64), never by
// reinterpreting storage.
//
// Split into three socket-free steps so each is testable without a socket:
//   extract_frames()  running byte buffer -> complete InboundFrames + a status
//   decode_payload()  one framed payload  -> a Command (or MalformedSide)
//   encode_response() / encode_protocol_reject()  -> outbound frame bytes

namespace mercury::gateway::wire {

static_assert(CHAR_BIT == 8, "the binary protocol assumes 8-bit bytes");

// --- protocol constants --------------------------------------------------------

inline constexpr std::uint8_t kProtocolVersion = 0x01;

inline constexpr std::size_t kHeaderSize = 12;

// Exact payload size for each message type.
inline constexpr std::size_t kNewPayloadSize = 25;
inline constexpr std::size_t kCancelPayloadSize = 8;
inline constexpr std::size_t kReplacePayloadSize = 24;
inline constexpr std::size_t kExecutionPayloadSize = 33;
inline constexpr std::size_t kAckPayloadSize = 25;
inline constexpr std::size_t kRejectPayloadSize = 12;

// Inbound bound (client -> server): the largest request payload is NEW. This is
// the ONLY size bound extract_frames enforces, and it is a PER-FRAME bound - the
// running accumulator may legitimately hold many concatenated complete frames.
inline constexpr std::size_t kMaxInboundPayloadSize = kNewPayloadSize;                    // 25
inline constexpr std::size_t kMaxInboundFrameSize = kHeaderSize + kMaxInboundPayloadSize; // 37

// Protocol-wide bound (either direction): the largest payload is EXECUTION. Used
// for client / test buffer sizing; it is never applied to an inbound frame.
inline constexpr std::size_t kMaxPayloadSize = kExecutionPayloadSize;       // 33
inline constexpr std::size_t kMaxFrameSize = kHeaderSize + kMaxPayloadSize; // 45

// --- message type codes ------------------------------------------------------

enum class MsgType : std::uint8_t {
  // inbound (client -> server)
  New = 0x01,
  Cancel = 0x02,
  Replace = 0x03,
  // outbound (server -> client)
  Execution = 0x11,
  Ack = 0x12,
  Reject = 0x13,
};

// --- ACK status codes ------------------------------------------------------

enum class AckStatus : std::uint8_t {
  Rested = 0x00,          // NEW / REPLACE: no fill, full quantity rests
  PartiallyFilled = 0x01, // NEW / REPLACE: some filled, remainder rests
  Filled = 0x02,          // NEW / REPLACE: fully filled, nothing rests
  Cancelled = 0x03,       // CANCEL: a resting order was removed
  NotFound = 0x04,        // CANCEL / REPLACE: id not resting (normal outcome)
};

// --- REJECT category + reason codes -------------------------------------

enum class RejectCategory : std::uint8_t {
  Business = 0x00, // connection stays open
  Protocol = 0x01, // connection closes after the reject flushes
};

enum class RejectReason : std::uint8_t {
  // business (< 0x40): connection stays open
  InvalidOrder = 0x01,   // a domain type rejected a value (zero id, non-positive price/qty)
  DuplicateId = 0x02,    // NEW with an id already resting
  EngineRejected = 0x03, // MatchingEngine threw std::invalid_argument unexpectedly
  // protocol (>= 0x40): connection closes after flush
  UnsupportedVersion = 0x40,
  UnknownMsgType = 0x41,
  BadPayloadLength = 0x42,
  FrameTooLarge = 0x43,
  MalformedEnum = 0x44,
  BadFlags = 0x45,
};

// --- big-endian scalar helpers ---------------------------------------------
//
// Byte-at-a-time shift/mask on unsigned values: no dependence on host byte
// order, no type punning, no memcpy of aggregates. put_i64 relies only on
// signed->unsigned conversion being well-defined and modular for every input;
// get_i64 reconstructs the value by arithmetic with every intermediate in range
// (see wire.cpp), so it does not even lean on the C++20 two's-complement
// representation guarantee.

void put_u16(std::byte* dst, std::uint16_t value) noexcept;
void put_u32(std::byte* dst, std::uint32_t value) noexcept;
void put_u64(std::byte* dst, std::uint64_t value) noexcept;
void put_i64(std::byte* dst, std::int64_t value) noexcept;

[[nodiscard]] std::uint16_t get_u16(const std::byte* src) noexcept;
[[nodiscard]] std::uint32_t get_u32(const std::byte* src) noexcept;
[[nodiscard]] std::uint64_t get_u64(const std::byte* src) noexcept;
[[nodiscard]] std::int64_t get_i64(const std::byte* src) noexcept;

// --- inbound framing (replaces extract_lines) --------------------------

enum class FrameError : std::uint8_t {
  None,
  UnsupportedVersion, // header version != kProtocolVersion
  UnknownType,        // header msg_type not an inbound type
  BadFlags,           // header flags != 0
  BadPayloadLength,   // payload_len within bound but != the exact size for the type
  FrameTooLarge,      // payload_len > kMaxInboundPayloadSize
};

// One complete, header-valid inbound frame. `payload` is exactly the size
// mandated for `msg_type`.
struct InboundFrame {
  std::uint8_t msg_type = 0;
  std::uint32_t correlation_id = 0;
  std::vector<std::byte> payload;
};

struct FrameExtraction {
  std::vector<InboundFrame> frames;       // every complete, header-valid frame, in order
  FrameError error = FrameError::None;    // first structural header error, if any
  std::uint32_t error_correlation_id = 0; // correlation id from the offending header
};

// Pull every complete, header-valid frame out of `buffer` in order, erasing the
// consumed bytes from its front. A trailing incomplete frame (partial header, or
// a valid header whose payload has not fully arrived) is left in `buffer` for
// the next call. On the first structurally invalid header, extraction stops with
// `error` set and the offending bytes left in `buffer`; frames parsed before it
// are still returned. The caller emits the matching protocol REJECT, discards
// `buffer`, and closes after the reject flushes.
//
// This is a PER-FRAME check: `buffer` may hold many concatenated complete frames
// (e.g. 100 CANCELs in one read) and all are drained; only an oversized or
// malformed individual frame is rejected.
[[nodiscard]] FrameExtraction extract_frames(std::string& buffer);

// --- inbound decode (replaces parse_command) --------------------------

enum class DecodeError : std::uint8_t {
  None,
  MalformedSide, // NEW `side` byte outside {0, 1}
};

struct DecodeResult {
  std::optional<Command> command; // engaged iff error == None
  DecodeError error = DecodeError::None;
};

// Decode one already-framed payload into a Command. Precondition: `msg_type` is
// an inbound type and `payload.size()` is exactly the size for that type - both
// guaranteed by extract_frames. The only decode-time failure is a NEW `side`
// byte outside {0, 1}.
[[nodiscard]] DecodeResult decode_payload(std::uint8_t msg_type,
                                          std::span<const std::byte> payload);

// --- outbound encode (replaces serialize_response) -------------------

// One frame: a 12-byte header (version, type, flags = 0, payload length,
// correlation id) followed by `payload`.
[[nodiscard]] std::string encode_frame(MsgType type, std::uint32_t correlation_id,
                                       std::span<const std::byte> payload);

// The frames for one applied request: zero or more EXECUTION frames followed by
// exactly one terminal ACK, or a single business REJECT for an ErrorResponse.
// Every frame carries `correlation_id`.
[[nodiscard]] std::string encode_response(const Response& response, std::uint32_t correlation_id);

// A single protocol REJECT (category = Protocol), for the Session framing path.
[[nodiscard]] std::string encode_protocol_reject(RejectReason reason, std::uint64_t order_id,
                                                 std::uint32_t correlation_id);

// The protocol REJECT reason for a framing error.
[[nodiscard]] RejectReason to_reject_reason(FrameError error) noexcept;

} // namespace mercury::gateway::wire

#endif // MERCURY_GATEWAY_WIRE_HPP
