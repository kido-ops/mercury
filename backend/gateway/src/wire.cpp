#include "mercury/gateway/wire.hpp"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

#include "mercury/types.hpp"

namespace mercury::gateway::wire {

// --- big-endian scalar helpers ---------------------------------------------

void put_u16(std::byte* dst, std::uint16_t value) noexcept {
  dst[0] = static_cast<std::byte>((value >> 8) & 0xFFU);
  dst[1] = static_cast<std::byte>(value & 0xFFU);
}

void put_u32(std::byte* dst, std::uint32_t value) noexcept {
  dst[0] = static_cast<std::byte>((value >> 24) & 0xFFU);
  dst[1] = static_cast<std::byte>((value >> 16) & 0xFFU);
  dst[2] = static_cast<std::byte>((value >> 8) & 0xFFU);
  dst[3] = static_cast<std::byte>(value & 0xFFU);
}

void put_u64(std::byte* dst, std::uint64_t value) noexcept {
  dst[0] = static_cast<std::byte>((value >> 56) & 0xFFU);
  dst[1] = static_cast<std::byte>((value >> 48) & 0xFFU);
  dst[2] = static_cast<std::byte>((value >> 40) & 0xFFU);
  dst[3] = static_cast<std::byte>((value >> 32) & 0xFFU);
  dst[4] = static_cast<std::byte>((value >> 24) & 0xFFU);
  dst[5] = static_cast<std::byte>((value >> 16) & 0xFFU);
  dst[6] = static_cast<std::byte>((value >> 8) & 0xFFU);
  dst[7] = static_cast<std::byte>(value & 0xFFU);
}

void put_i64(std::byte* dst, std::int64_t value) noexcept {
  // signed -> unsigned is well-defined and modular for every input (including
  // INT64_MIN); the modular result is exactly the 64-bit two's-complement bit
  // pattern the wire contract calls for.
  put_u64(dst, static_cast<std::uint64_t>(value));
}

std::uint16_t get_u16(const std::byte* src) noexcept {
  return static_cast<std::uint16_t>((std::to_integer<unsigned>(src[0]) << 8) |
                                    std::to_integer<unsigned>(src[1]));
}

std::uint32_t get_u32(const std::byte* src) noexcept {
  return (std::to_integer<std::uint32_t>(src[0]) << 24) |
         (std::to_integer<std::uint32_t>(src[1]) << 16) |
         (std::to_integer<std::uint32_t>(src[2]) << 8) | std::to_integer<std::uint32_t>(src[3]);
}

std::uint64_t get_u64(const std::byte* src) noexcept {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < 8; ++i) {
    value = (value << 8) | std::to_integer<std::uint64_t>(src[i]);
  }
  return value;
}

std::int64_t get_i64(const std::byte* src) noexcept {
  const std::uint64_t bits = get_u64(src);
  constexpr std::uint64_t kSignBit = std::uint64_t{1} << 63; // 2^63
  if (bits < kSignBit) {
    return static_cast<std::int64_t>(bits); // in [0, 2^63-1]: in range, exact
  }
  // bits in [2^63, 2^64-1] encodes a negative value v = bits - 2^64.
  // Compute it as (bits - 2^63) + INT64_MIN, both parts representable:
  //   w = bits - 2^63  in [0, 2^63-1]  -> fits int64_t
  //   w + INT64_MIN    in [-2^63, -1]  -> no signed overflow
  const auto w = static_cast<std::int64_t>(bits - kSignBit);
  return w + std::numeric_limits<std::int64_t>::min();
}

namespace {

// Exact inbound payload size for a message type, or nullopt if the type is not
// an inbound type.
std::optional<std::size_t> inbound_payload_size(std::uint8_t msg_type) noexcept {
  switch (msg_type) {
  case static_cast<std::uint8_t>(MsgType::New):
    return kNewPayloadSize;
  case static_cast<std::uint8_t>(MsgType::Cancel):
    return kCancelPayloadSize;
  case static_cast<std::uint8_t>(MsgType::Replace):
    return kReplacePayloadSize;
  default:
    return std::nullopt;
  }
}

std::byte side_byte(Side side) noexcept {
  return static_cast<std::byte>(side == Side::Buy ? 0U : 1U);
}

std::array<std::byte, kExecutionPayloadSize> encode_execution_payload(const FillLine& fill) {
  std::array<std::byte, kExecutionPayloadSize> payload{};
  put_u64(payload.data(), fill.maker_id);
  put_u64(payload.data() + 8, fill.taker_id);
  put_i64(payload.data() + 16, fill.price);
  put_i64(payload.data() + 24, fill.quantity);
  payload[32] = side_byte(fill.aggressor);
  return payload;
}

std::array<std::byte, kAckPayloadSize> encode_ack_payload(std::uint64_t order_id, AckStatus status,
                                                          std::int64_t filled_qty,
                                                          std::int64_t resting_qty) {
  std::array<std::byte, kAckPayloadSize> payload{};
  put_u64(payload.data(), order_id);
  payload[8] = static_cast<std::byte>(static_cast<std::uint8_t>(status));
  put_i64(payload.data() + 9, filled_qty);
  put_i64(payload.data() + 17, resting_qty);
  return payload;
}

std::array<std::byte, kRejectPayloadSize>
encode_reject_payload(std::uint64_t order_id, RejectReason reason, RejectCategory category) {
  std::array<std::byte, kRejectPayloadSize> payload{};
  put_u64(payload.data(), order_id);
  payload[8] = static_cast<std::byte>(static_cast<std::uint8_t>(reason));
  payload[9] = static_cast<std::byte>(static_cast<std::uint8_t>(category));
  put_u16(payload.data() + 10, std::uint16_t{0}); // reserved
  return payload;
}

AckStatus outcome_to_status(MatchOutcome outcome) noexcept {
  switch (outcome) {
  case MatchOutcome::Rested:
    return AckStatus::Rested;
  case MatchOutcome::Filled:
    return AckStatus::Filled;
  case MatchOutcome::PartiallyFilled:
    return AckStatus::PartiallyFilled;
  }
  return AckStatus::Rested; // unreachable
}

// Map a Phase-3A-style ErrorResponse token to a binary business reject.
struct BusinessReject {
  RejectReason reason;
  std::uint64_t order_id;
};

BusinessReject map_business_reject(const ErrorResponse& error) {
  if (error.reason == "duplicate_id") {
    std::uint64_t order_id = 0;
    std::from_chars(error.detail.data(), error.detail.data() + error.detail.size(), order_id);
    return {.reason = RejectReason::DuplicateId, .order_id = order_id};
  }
  if (error.reason == "invalid_order") {
    return {.reason = RejectReason::InvalidOrder, .order_id = 0};
  }
  return {.reason = RejectReason::EngineRejected, .order_id = 0};
}

} // namespace

// --- inbound framing -------------------------------------------------------

FrameExtraction extract_frames(std::string& buffer) {
  FrameExtraction result;

  for (;;) {
    if (buffer.size() < kHeaderSize) {
      break; // incomplete header
    }

    std::array<std::byte, kHeaderSize> header{};
    for (std::size_t i = 0; i < kHeaderSize; ++i) {
      header[i] = static_cast<std::byte>(static_cast<unsigned char>(buffer[i]));
    }

    const auto version = std::to_integer<std::uint8_t>(header[0]);
    const auto msg_type = std::to_integer<std::uint8_t>(header[1]);
    const std::uint16_t flags = get_u16(&header[2]);
    const std::uint32_t payload_len = get_u32(&header[4]);
    const std::uint32_t correlation_id = get_u32(&header[8]);

    const auto stop = [&](FrameError error) {
      result.error = error;
      result.error_correlation_id = correlation_id;
    };

    if (version != kProtocolVersion) {
      stop(FrameError::UnsupportedVersion);
      return result;
    }
    const std::optional<std::size_t> expected = inbound_payload_size(msg_type);
    if (!expected.has_value()) {
      stop(FrameError::UnknownType);
      return result;
    }
    if (flags != 0) {
      stop(FrameError::BadFlags);
      return result;
    }
    if (payload_len > kMaxInboundPayloadSize) {
      stop(FrameError::FrameTooLarge);
      return result;
    }
    if (payload_len != *expected) {
      stop(FrameError::BadPayloadLength);
      return result;
    }

    const std::size_t frame_size = kHeaderSize + payload_len;
    if (buffer.size() < frame_size) {
      break; // header valid, payload not fully arrived yet
    }

    InboundFrame frame;
    frame.msg_type = msg_type;
    frame.correlation_id = correlation_id;
    frame.payload.resize(payload_len);
    for (std::size_t i = 0; i < payload_len; ++i) {
      frame.payload[i] =
          static_cast<std::byte>(static_cast<unsigned char>(buffer[kHeaderSize + i]));
    }
    result.frames.push_back(std::move(frame));
    buffer.erase(0, frame_size);
  }

  return result;
}

// --- inbound decode -------------------------------------------------------

DecodeResult decode_payload(std::uint8_t msg_type, std::span<const std::byte> payload) {
  DecodeResult result;

  switch (msg_type) {
  case static_cast<std::uint8_t>(MsgType::New): {
    NewCommand command;
    command.order_id = get_u64(payload.data());
    command.price = get_i64(payload.data() + 8);
    command.quantity = get_i64(payload.data() + 16);
    const auto side = std::to_integer<std::uint8_t>(payload[24]);
    if (side == 0) {
      command.side = Side::Buy;
    } else if (side == 1) {
      command.side = Side::Sell;
    } else {
      result.error = DecodeError::MalformedSide;
      return result;
    }
    result.command = command;
    return result;
  }
  case static_cast<std::uint8_t>(MsgType::Cancel): {
    CancelCommand command;
    command.order_id = get_u64(payload.data());
    result.command = command;
    return result;
  }
  case static_cast<std::uint8_t>(MsgType::Replace): {
    ReplaceCommand command;
    command.order_id = get_u64(payload.data());
    command.price = get_i64(payload.data() + 8);
    command.quantity = get_i64(payload.data() + 16);
    result.command = command;
    return result;
  }
  default:
    return result; // unreachable: extract_frames rejects unknown types
  }
}

// --- outbound encode -------------------------------------------------------

std::string encode_frame(MsgType type, std::uint32_t correlation_id,
                         std::span<const std::byte> payload) {
  std::array<std::byte, kHeaderSize> header{};
  header[0] = static_cast<std::byte>(kProtocolVersion);
  header[1] = static_cast<std::byte>(static_cast<std::uint8_t>(type));
  put_u16(&header[2], std::uint16_t{0}); // flags
  put_u32(&header[4], static_cast<std::uint32_t>(payload.size()));
  put_u32(&header[8], correlation_id);

  std::string out;
  out.reserve(kHeaderSize + payload.size());
  for (const std::byte octet : header) {
    out.push_back(static_cast<char>(std::to_integer<unsigned char>(octet)));
  }
  for (const std::byte octet : payload) {
    out.push_back(static_cast<char>(std::to_integer<unsigned char>(octet)));
  }
  return out;
}

std::string encode_response(const Response& response, std::uint32_t correlation_id) {
  std::string out;

  std::visit(
      [&](const auto& concrete) {
        using T = std::decay_t<decltype(concrete)>;

        if constexpr (std::is_same_v<T, NewResponse>) {
          for (const FillLine& fill : concrete.fills) {
            out += encode_frame(MsgType::Execution, correlation_id, encode_execution_payload(fill));
          }
          out += encode_frame(MsgType::Ack, correlation_id,
                              encode_ack_payload(concrete.order_id,
                                                 outcome_to_status(concrete.outcome),
                                                 concrete.filled_qty, concrete.resting_qty));

        } else if constexpr (std::is_same_v<T, ReplaceResponse>) {
          if (!concrete.replaced) {
            out += encode_frame(MsgType::Ack, correlation_id,
                                encode_ack_payload(concrete.order_id, AckStatus::NotFound, 0, 0));
            return;
          }
          for (const FillLine& fill : concrete.fills) {
            out += encode_frame(MsgType::Execution, correlation_id, encode_execution_payload(fill));
          }
          const AckStatus status = concrete.outcome.has_value()
                                       ? outcome_to_status(*concrete.outcome)
                                       : AckStatus::Rested;
          out += encode_frame(MsgType::Ack, correlation_id,
                              encode_ack_payload(concrete.order_id, status, concrete.filled_qty,
                                                 concrete.resting_qty));

        } else if constexpr (std::is_same_v<T, CancelResponse>) {
          out += encode_frame(
              MsgType::Ack, correlation_id,
              encode_ack_payload(concrete.order_id,
                                 concrete.cancelled ? AckStatus::Cancelled : AckStatus::NotFound, 0,
                                 0));

        } else if constexpr (std::is_same_v<T, ErrorResponse>) {
          const BusinessReject reject = map_business_reject(concrete);
          out += encode_frame(
              MsgType::Reject, correlation_id,
              encode_reject_payload(reject.order_id, reject.reason, RejectCategory::Business));
        }
      },
      response);

  return out;
}

std::string encode_protocol_reject(RejectReason reason, std::uint64_t order_id,
                                   std::uint32_t correlation_id) {
  return encode_frame(MsgType::Reject, correlation_id,
                      encode_reject_payload(order_id, reason, RejectCategory::Protocol));
}

RejectReason to_reject_reason(FrameError error) noexcept {
  switch (error) {
  case FrameError::UnsupportedVersion:
    return RejectReason::UnsupportedVersion;
  case FrameError::UnknownType:
    return RejectReason::UnknownMsgType;
  case FrameError::BadFlags:
    return RejectReason::BadFlags;
  case FrameError::BadPayloadLength:
    return RejectReason::BadPayloadLength;
  case FrameError::FrameTooLarge:
    return RejectReason::FrameTooLarge;
  case FrameError::None:
    return RejectReason::EngineRejected; // unreachable
  }
  return RejectReason::EngineRejected;
}

} // namespace mercury::gateway::wire
