#include "mercury/gateway/wire.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "mercury/gateway/command.hpp"
#include "mercury/gateway/response.hpp"
#include "mercury/types.hpp"

#include <gtest/gtest.h>

// Byte-exact tests for the v1 binary order-entry codec. NO socket.
//
// Every expected byte sequence below is written BY HAND from
// docs/decisions/0011-binary-order-entry-protocol.md. None is produced by
// calling the production encoder under test.

namespace {

namespace w = mercury::gateway::wire;
using mercury::Side;
using mercury::gateway::CancelCommand;
using mercury::gateway::CancelResponse;
using mercury::gateway::ErrorResponse;
using mercury::gateway::FillLine;
using mercury::gateway::MatchOutcome;
using mercury::gateway::NewCommand;
using mercury::gateway::NewResponse;
using mercury::gateway::ReplaceCommand;
using mercury::gateway::ReplaceResponse;
using mercury::gateway::Response;

// Assemble a byte string from integer literals.
std::string b(std::initializer_list<int> values) {
  std::string out;
  out.reserve(values.size());
  for (const int value : values) {
    out.push_back(static_cast<char>(static_cast<unsigned char>(value)));
  }
  return out;
}

std::span<const std::byte> sp(const std::string& s) {
  return std::as_bytes(std::span<const char>(s.data(), s.size()));
}

std::string hex(const std::string& s) {
  static const char* const digits = "0123456789abcdef";
  std::string out;
  for (const char raw : s) {
    const auto c = static_cast<unsigned char>(raw);
    out.push_back(digits[c >> 4]);
    out.push_back(digits[c & 0x0FU]);
    out.push_back(' ');
  }
  return out;
}

// Compare byte strings, reporting the diff as space-separated hex.
#define EXPECT_BYTES_EQ(actual, expected) EXPECT_EQ(hex(actual), hex(expected))

// Pull the decoded command of type T out of a DecodeResult, failing the test (and
// returning a default T) if decoding did not produce one.
template <typename T> T command_as(const w::DecodeResult& result) {
  EXPECT_EQ(result.error, w::DecodeError::None);
  if (!result.command.has_value()) {
    ADD_FAILURE() << "decode produced no command";
    return T{};
  }
  return std::get<T>(*result.command);
}

// ===================================================================
// Constants: the size table is internally consistent.
// ===================================================================

TEST(WireConstants, PayloadAndFrameSizes) {
  EXPECT_EQ(w::kHeaderSize, 12U);
  EXPECT_EQ(w::kNewPayloadSize, 25U);
  EXPECT_EQ(w::kCancelPayloadSize, 8U);
  EXPECT_EQ(w::kReplacePayloadSize, 24U);
  EXPECT_EQ(w::kExecutionPayloadSize, 33U);
  EXPECT_EQ(w::kAckPayloadSize, 25U);
  EXPECT_EQ(w::kRejectPayloadSize, 12U);

  EXPECT_EQ(w::kMaxInboundPayloadSize, 25U); // = NEW, the largest request
  EXPECT_EQ(w::kMaxInboundFrameSize, 37U);   // 12 + 25
  EXPECT_EQ(w::kMaxPayloadSize, 33U);        // = EXECUTION, the largest overall
  EXPECT_EQ(w::kMaxFrameSize, 45U);          // 12 + 33
  EXPECT_EQ(w::kProtocolVersion, 0x01);
}

// ===================================================================
// Scalar helpers: exact big-endian bytes + round trips.
// ===================================================================

TEST(WireScalars, PutGetU16) {
  for (const std::uint16_t value :
       {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{0x0102}, std::uint16_t{0xFFFF}}) {
    std::array<std::byte, 2> buf{};
    w::put_u16(buf.data(), value);
    EXPECT_EQ(w::get_u16(buf.data()), value);
  }
  std::array<std::byte, 2> buf{};
  w::put_u16(buf.data(), 0x0102);
  EXPECT_EQ(std::to_integer<int>(buf[0]), 0x01);
  EXPECT_EQ(std::to_integer<int>(buf[1]), 0x02);
}

TEST(WireScalars, PutGetU32) {
  for (const std::uint32_t value : {0U, 1U, 0x01020304U, 0xFFFFFFFFU}) {
    std::array<std::byte, 4> buf{};
    w::put_u32(buf.data(), value);
    EXPECT_EQ(w::get_u32(buf.data()), value);
  }
  std::array<std::byte, 4> buf{};
  w::put_u32(buf.data(), 0x01020304U);
  EXPECT_EQ(b({std::to_integer<int>(buf[0]), std::to_integer<int>(buf[1]),
               std::to_integer<int>(buf[2]), std::to_integer<int>(buf[3])}),
            b({0x01, 0x02, 0x03, 0x04}));
}

TEST(WireScalars, PutGetU64) {
  for (const std::uint64_t value :
       {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{0x0102030405060708ULL},
        std::numeric_limits<std::uint64_t>::max()}) {
    std::array<std::byte, 8> buf{};
    w::put_u64(buf.data(), value);
    EXPECT_EQ(w::get_u64(buf.data()), value);
  }
  std::array<std::byte, 8> buf{};
  w::put_u64(buf.data(), 0x0102030405060708ULL);
  std::string got;
  for (const std::byte octet : buf) {
    got.push_back(static_cast<char>(std::to_integer<unsigned char>(octet)));
  }
  EXPECT_BYTES_EQ(got, b({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08}));
}

TEST(WireScalars, SignedI64ExactBytesAtBoundaries) {
  struct Case {
    std::int64_t value;
    std::string bytes;
  };
  const std::vector<Case> cases = {
      {0, b({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00})},
      {-1, b({0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF})},
      {std::numeric_limits<std::int64_t>::min(),
       b({0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00})},
      {std::numeric_limits<std::int64_t>::max(),
       b({0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF})},
      {1, b({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01})},
      {10050, b({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x42})},
  };
  for (const Case& c : cases) {
    std::array<std::byte, 8> buf{};
    w::put_i64(buf.data(), c.value);
    std::string got;
    for (const std::byte octet : buf) {
      got.push_back(static_cast<char>(std::to_integer<unsigned char>(octet)));
    }
    EXPECT_BYTES_EQ(got, c.bytes) << "value " << c.value;
    EXPECT_EQ(w::get_i64(sp(c.bytes).data()), c.value) << "value " << c.value;
  }
}

// ===================================================================
// Inbound decode: exact payload bytes -> Command.
// ===================================================================

TEST(WireDecode, NewBuyExactBytes) {
  // order_id=1, price=10050 (0x2742), quantity=200 (0xC8), side=BUY(0x00)
  const std::string payload = b({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, // order_id
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x42, // price
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC8, // quantity
                                 0x00});                                         // side BUY
  ASSERT_EQ(payload.size(), w::kNewPayloadSize);
  const auto cmd = command_as<NewCommand>(w::decode_payload(0x01, sp(payload)));
  EXPECT_EQ(cmd.order_id, 1U);
  EXPECT_EQ(cmd.price, 10050);
  EXPECT_EQ(cmd.quantity, 200);
  EXPECT_EQ(cmd.side, Side::Buy);
}

TEST(WireDecode, NewSellSideByte) {
  const std::string payload = b({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, //
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x63, //
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, //
                                 0x01});                                         // side SELL
  EXPECT_EQ(command_as<NewCommand>(w::decode_payload(0x01, sp(payload))).side, Side::Sell);
}

TEST(WireDecode, NewMalformedSide) {
  for (const int side : {0x02, 0x7F, 0xFF}) {
    std::string payload = b({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, //
                             0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x64, //
                             0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0A, //
                             side});
    const w::DecodeResult result = w::decode_payload(0x01, sp(payload));
    EXPECT_EQ(result.error, w::DecodeError::MalformedSide) << "side " << side;
    EXPECT_FALSE(result.command.has_value());
  }
}

TEST(WireDecode, NewExtremeIntegers) {
  const std::string payload = b({0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, // order_id max
                                 0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, // price INT64_MAX
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, // quantity 1
                                 0x00});
  const auto cmd = command_as<NewCommand>(w::decode_payload(0x01, sp(payload)));
  EXPECT_EQ(cmd.order_id, std::numeric_limits<std::uint64_t>::max());
  EXPECT_EQ(cmd.price, std::numeric_limits<std::int64_t>::max());
  EXPECT_EQ(cmd.quantity, 1);
}

TEST(WireDecode, CancelExactBytes) {
  const std::string payload = b({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2A}); // order_id=42
  ASSERT_EQ(payload.size(), w::kCancelPayloadSize);
  EXPECT_EQ(command_as<CancelCommand>(w::decode_payload(0x02, sp(payload))).order_id, 42U);
}

TEST(WireDecode, ReplaceExactBytes) {
  // order_id=7, new_price=10075 (0x275B), new_quantity=150 (0x96)
  const std::string payload = b({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, //
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x5B, //
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x96});
  ASSERT_EQ(payload.size(), w::kReplacePayloadSize);
  const auto cmd = command_as<ReplaceCommand>(w::decode_payload(0x03, sp(payload)));
  EXPECT_EQ(cmd.order_id, 7U);
  EXPECT_EQ(cmd.price, 10075);
  EXPECT_EQ(cmd.quantity, 150);
}

// ===================================================================
// Inbound framing: extract_frames.
// ===================================================================

std::string new_frame(std::uint32_t corr, std::uint64_t id, std::int64_t price, std::int64_t qty,
                      int side) {
  std::array<std::byte, 8> tmp{};
  std::string payload;
  w::put_u64(tmp.data(), id);
  for (const std::byte o : tmp)
    payload.push_back(static_cast<char>(std::to_integer<unsigned>(o)));
  w::put_i64(tmp.data(), price);
  for (const std::byte o : tmp)
    payload.push_back(static_cast<char>(std::to_integer<unsigned>(o)));
  w::put_i64(tmp.data(), qty);
  for (const std::byte o : tmp)
    payload.push_back(static_cast<char>(std::to_integer<unsigned>(o)));
  payload.push_back(static_cast<char>(side));
  // header, hand-built
  std::string frame = b({0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x19});
  std::array<std::byte, 4> c{};
  w::put_u32(c.data(), corr);
  for (const std::byte o : c)
    frame.push_back(static_cast<char>(std::to_integer<unsigned>(o)));
  frame += payload;
  return frame;
}

std::string cancel_frame(std::uint32_t corr, std::uint64_t id) {
  std::string frame = b({0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08});
  std::array<std::byte, 4> c{};
  w::put_u32(c.data(), corr);
  for (const std::byte o : c)
    frame.push_back(static_cast<char>(std::to_integer<unsigned>(o)));
  std::array<std::byte, 8> p{};
  w::put_u64(p.data(), id);
  for (const std::byte o : p)
    frame.push_back(static_cast<char>(std::to_integer<unsigned>(o)));
  return frame;
}

TEST(WireFraming, TooShortHeaderIsRetained) {
  std::string buffer = b({0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00}); // 11
  const w::FrameExtraction result = w::extract_frames(buffer);
  EXPECT_TRUE(result.frames.empty());
  EXPECT_EQ(result.error, w::FrameError::None);
  EXPECT_EQ(buffer.size(), 11U); // untouched
}

TEST(WireFraming, HeaderFragmentedAcrossTwoAppends) {
  const std::string whole = cancel_frame(0x11223344, 5);
  std::string buffer = whole.substr(0, 6);
  EXPECT_TRUE(w::extract_frames(buffer).frames.empty());
  buffer += whole.substr(6);
  const w::FrameExtraction result = w::extract_frames(buffer);
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0].msg_type, 0x02);
  EXPECT_EQ(result.frames[0].correlation_id, 0x11223344U);
  EXPECT_TRUE(buffer.empty());
}

TEST(WireFraming, PayloadFragmented) {
  const std::string whole = new_frame(0xABCD, 1, 100, 10, 0);
  std::string buffer = whole.substr(0, 12 + 17); // header + partial payload
  EXPECT_TRUE(w::extract_frames(buffer).frames.empty());
  EXPECT_EQ(buffer.size(), 29U); // header valid, payload not complete: retained
  buffer += whole.substr(12 + 17);
  const w::FrameExtraction result = w::extract_frames(buffer);
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0].payload.size(), w::kNewPayloadSize);
  EXPECT_TRUE(buffer.empty());
}

TEST(WireFraming, MultipleFramesInOneBuffer) {
  std::string buffer = cancel_frame(1, 10) + cancel_frame(2, 20) + cancel_frame(3, 30);
  const w::FrameExtraction result = w::extract_frames(buffer);
  ASSERT_EQ(result.frames.size(), 3U);
  EXPECT_EQ(result.frames[0].correlation_id, 1U);
  EXPECT_EQ(result.frames[1].correlation_id, 2U);
  EXPECT_EQ(result.frames[2].correlation_id, 3U);
  EXPECT_EQ(result.error, w::FrameError::None);
  EXPECT_TRUE(buffer.empty());
}

TEST(WireFraming, CompleteFramePlusPartialNext) {
  const std::string second = cancel_frame(2, 20);
  std::string buffer = cancel_frame(1, 10) + second.substr(0, 5);
  const w::FrameExtraction result = w::extract_frames(buffer);
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0].correlation_id, 1U);
  EXPECT_EQ(buffer, second.substr(0, 5)); // trailing partial retained verbatim
}

TEST(WireFraming, OneByteAtATime) {
  const std::string whole = new_frame(0x42, 3, 500, 25, 1);
  std::string buffer;
  for (std::size_t i = 0; i + 1 < whole.size(); ++i) {
    buffer.push_back(whole[i]);
    ASSERT_TRUE(w::extract_frames(buffer).frames.empty()) << "at byte " << i;
  }
  buffer.push_back(whole.back());
  const w::FrameExtraction result = w::extract_frames(buffer);
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0].correlation_id, 0x42U);
  EXPECT_TRUE(buffer.empty());
}

TEST(WireFraming, UnsupportedVersion) {
  std::string buffer = cancel_frame(0xDEAD, 1);
  buffer[0] = 0x02;
  const w::FrameExtraction result = w::extract_frames(buffer);
  EXPECT_TRUE(result.frames.empty());
  EXPECT_EQ(result.error, w::FrameError::UnsupportedVersion);
  EXPECT_EQ(result.error_correlation_id, 0xDEADU);
}

TEST(WireFraming, UnknownType) {
  for (const int type : {0x00, 0x11, 0x12, 0x13, 0x7F}) {
    std::string buffer = cancel_frame(0x1234, 1);
    buffer[1] = static_cast<char>(type);
    const w::FrameExtraction result = w::extract_frames(buffer);
    EXPECT_EQ(result.error, w::FrameError::UnknownType) << "type " << type;
    EXPECT_EQ(result.error_correlation_id, 0x1234U);
  }
}

TEST(WireFraming, NonZeroFlags) {
  std::string buffer = cancel_frame(0x9, 1);
  buffer[2] = 0x00;
  buffer[3] = 0x01; // flags = 0x0001
  const w::FrameExtraction result = w::extract_frames(buffer);
  EXPECT_EQ(result.error, w::FrameError::BadFlags);
}

TEST(WireFraming, ExactPayloadLengthMismatch) {
  std::string buffer = new_frame(0x7, 1, 100, 10, 0);
  buffer[7] = 0x18; // payload_len = 24, not the 25 a NEW requires
  const w::FrameExtraction result = w::extract_frames(buffer);
  EXPECT_EQ(result.error, w::FrameError::BadPayloadLength);
}

TEST(WireFraming, InboundPayloadLen26IsFrameTooLarge) {
  std::string buffer = new_frame(0x7, 1, 100, 10, 0);
  buffer[7] = 0x1A; // 26 > kMaxInboundPayloadSize (25)
  const w::FrameExtraction result = w::extract_frames(buffer);
  EXPECT_EQ(result.error, w::FrameError::FrameTooLarge);
}

TEST(WireFraming, InboundPayloadLen33IsFrameTooLarge) {
  // 33 is EXECUTION's size; it must still be unreachable on an inbound frame.
  std::string buffer = new_frame(0x7, 1, 100, 10, 0);
  buffer[7] = 0x21; // 33
  const w::FrameExtraction result = w::extract_frames(buffer);
  EXPECT_EQ(result.error, w::FrameError::FrameTooLarge);
}

TEST(WireFraming, GoodFramesBeforeABadHeaderAreReturned) {
  std::string bad = cancel_frame(0xBAD, 9);
  bad[0] = 0x02; // unsupported version
  std::string buffer = cancel_frame(1, 10) + cancel_frame(2, 20) + bad;
  const w::FrameExtraction result = w::extract_frames(buffer);
  ASSERT_EQ(result.frames.size(), 2U);
  EXPECT_EQ(result.frames[0].correlation_id, 1U);
  EXPECT_EQ(result.frames[1].correlation_id, 2U);
  EXPECT_EQ(result.error, w::FrameError::UnsupportedVersion);
  EXPECT_EQ(result.error_correlation_id, 0xBADU);
}

// ===================================================================
// Outbound encode: exact frame bytes.
// ===================================================================

TEST(WireEncode, FrameHeaderLayout) {
  const std::string payload = b({0xAA});
  const std::string frame = w::encode_frame(w::MsgType::Ack, 0x01020304U, sp(payload));
  EXPECT_BYTES_EQ(
      frame, b({0x01, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x02, 0x03, 0x04, 0xAA}));
}

TEST(WireEncode, AckRestedExactBytes) {
  const NewResponse response{.order_id = 1,
                             .fills = {},
                             .outcome = MatchOutcome::Rested,
                             .filled_qty = 0,
                             .resting_qty = 10};
  const std::string bytes = w::encode_response(response, 0x00000001U);
  EXPECT_BYTES_EQ(bytes, b({0x01, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x19,    // hdr, len 25
                            0x00, 0x00, 0x00, 0x01,                            // correlation id
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,    // order_id
                            0x00,                                              // status RESTED
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,    // filled 0
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0A})); // resting 10
}

TEST(WireEncode, ExecutionThenAckFilledExactBytes) {
  // maker=1 taker=2 price=10050 qty=40 aggressor=BUY ; then ACK FILLED filled=40
  const NewResponse response{
      .order_id = 2,
      .fills = {FillLine{
          .maker_id = 1, .taker_id = 2, .price = 10050, .quantity = 40, .aggressor = Side::Buy}},
      .outcome = MatchOutcome::Filled,
      .filled_qty = 40,
      .resting_qty = 0};
  const std::string bytes = w::encode_response(response, 0x00000009U);

  const std::string expected =
      b({0x01, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21,   // EXECUTION hdr, len 33
         0x00, 0x00, 0x00, 0x09,                           // correlation id
         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,   // maker_order_id
         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02,   // taker_order_id
         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x42,   // price 10050
         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28,   // quantity 40
         0x00,                                             // aggressor BUY
         0x01, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x19,   // ACK hdr, len 25
         0x00, 0x00, 0x00, 0x09,                           // correlation id
         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02,   // order_id
         0x02,                                             // status FILLED
         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28,   // filled 40
         0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}); // resting 0
  EXPECT_BYTES_EQ(bytes, expected);
}

TEST(WireEncode, MultipleExecutionsThenTerminalAck) {
  const NewResponse response{
      .order_id = 5,
      .fills =
          {FillLine{
               .maker_id = 10, .taker_id = 5, .price = 100, .quantity = 4, .aggressor = Side::Sell},
           FillLine{
               .maker_id = 11, .taker_id = 5, .price = 99, .quantity = 6, .aggressor = Side::Sell}},
      .outcome = MatchOutcome::PartiallyFilled,
      .filled_qty = 10,
      .resting_qty = 90};
  const std::string bytes = w::encode_response(response, 0x2A);

  // Three frames, in order: EXECUTION, EXECUTION, ACK.
  ASSERT_EQ(bytes.size(), (12 + 33) + (12 + 33) + (12 + 25));
  EXPECT_EQ(static_cast<unsigned char>(bytes[1]), 0x11);
  EXPECT_EQ(static_cast<unsigned char>(bytes[45 + 1]), 0x11);
  EXPECT_EQ(static_cast<unsigned char>(bytes[90 + 1]), 0x12);
  // aggressor byte of the first EXECUTION is SELL(1)
  EXPECT_EQ(static_cast<unsigned char>(bytes[12 + 32]), 0x01);
  // ACK status = PARTIALLY_FILLED(1)
  EXPECT_EQ(static_cast<unsigned char>(bytes[90 + 12 + 8]), 0x01);
}

TEST(WireEncode, AckStatusForEveryOutcome) {
  // The ACK is always the terminal frame; its 25-byte payload is the tail of the
  // output and the status byte is at offset 8 of that payload.
  auto status_of = [](const std::string& out) {
    return static_cast<unsigned char>(out.at(out.size() - w::kAckPayloadSize + 8));
  };

  EXPECT_EQ(status_of(w::encode_response(NewResponse{.order_id = 1,
                                                     .fills = {},
                                                     .outcome = MatchOutcome::Rested,
                                                     .filled_qty = 0,
                                                     .resting_qty = 5},
                                         1)),
            0x00);
  EXPECT_EQ(status_of(w::encode_response(NewResponse{.order_id = 1,
                                                     .fills = {FillLine{.maker_id = 2,
                                                                        .taker_id = 1,
                                                                        .price = 100,
                                                                        .quantity = 3,
                                                                        .aggressor = Side::Buy}},
                                                     .outcome = MatchOutcome::PartiallyFilled,
                                                     .filled_qty = 3,
                                                     .resting_qty = 2},
                                         1)),
            0x01);
  EXPECT_EQ(status_of(w::encode_response(NewResponse{.order_id = 1,
                                                     .fills = {FillLine{.maker_id = 2,
                                                                        .taker_id = 1,
                                                                        .price = 100,
                                                                        .quantity = 5,
                                                                        .aggressor = Side::Buy}},
                                                     .outcome = MatchOutcome::Filled,
                                                     .filled_qty = 5,
                                                     .resting_qty = 0},
                                         1)),
            0x02);
  EXPECT_EQ(status_of(w::encode_response(CancelResponse{.order_id = 7, .cancelled = true}, 1)),
            0x03);
  EXPECT_EQ(status_of(w::encode_response(CancelResponse{.order_id = 7, .cancelled = false}, 1)),
            0x04);
  EXPECT_EQ(status_of(w::encode_response(ReplaceResponse{.order_id = 7,
                                                         .replaced = false,
                                                         .fills = {},
                                                         .outcome = std::nullopt,
                                                         .filled_qty = 0,
                                                         .resting_qty = 0},
                                         1)),
            0x04);
}

TEST(WireEncode, BusinessRejectInvalidOrderExactBytes) {
  const std::string bytes =
      w::encode_response(ErrorResponse{.reason = "invalid_order", .detail = ""}, 0x00000007U);
  EXPECT_BYTES_EQ(bytes, b({0x01, 0x13, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, // REJECT hdr len 12
                            0x00, 0x00, 0x00, 0x07,                         // correlation id
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // order_id 0
                            0x01,                                           // reason INVALID_ORDER
                            0x00,                                           // category BUSINESS
                            0x00, 0x00}));                                  // reserved
}

TEST(WireEncode, BusinessRejectDuplicateIdCarriesOrderId) {
  const std::string bytes =
      w::encode_response(ErrorResponse{.reason = "duplicate_id", .detail = "42"}, 0x1U);
  EXPECT_BYTES_EQ(bytes, b({0x01, 0x13, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, //
                            0x00, 0x00, 0x00, 0x01,                         //
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2A, // order_id 42
                            0x02,                                           // reason DUPLICATE_ID
                            0x00,                                           // category BUSINESS
                            0x00, 0x00}));
}

TEST(WireEncode, ProtocolRejectExactBytes) {
  const std::string bytes =
      w::encode_protocol_reject(w::RejectReason::UnsupportedVersion, 0, 0xAABBCCDDU);
  EXPECT_BYTES_EQ(bytes, b({0x01, 0x13, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, //
                            0xAA, 0xBB, 0xCC, 0xDD,                         // correlation id echoed
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, //
                            0x40, // reason UNSUPPORTED_VERSION
                            0x01, // category PROTOCOL
                            0x00, 0x00}));
}

TEST(WireEncode, CorrelationIdPropagatesToEveryFrame) {
  const NewResponse response{
      .order_id = 5,
      .fills =
          {FillLine{
               .maker_id = 10, .taker_id = 5, .price = 100, .quantity = 4, .aggressor = Side::Buy},
           FillLine{
               .maker_id = 11, .taker_id = 5, .price = 100, .quantity = 6, .aggressor = Side::Buy}},
      .outcome = MatchOutcome::Filled,
      .filled_qty = 10,
      .resting_qty = 0};
  const std::string bytes = w::encode_response(response, 0xAABBCCDDU);
  ASSERT_EQ(bytes.size(), 45U + 45U + 37U);
  for (const std::size_t frame_start : {std::size_t{0}, std::size_t{45}, std::size_t{90}}) {
    EXPECT_EQ(static_cast<unsigned char>(bytes[frame_start + 8]), 0xAA);
    EXPECT_EQ(static_cast<unsigned char>(bytes[frame_start + 9]), 0xBB);
    EXPECT_EQ(static_cast<unsigned char>(bytes[frame_start + 10]), 0xCC);
    EXPECT_EQ(static_cast<unsigned char>(bytes[frame_start + 11]), 0xDD);
  }
}

TEST(WireEncode, ToRejectReasonMapping) {
  EXPECT_EQ(w::to_reject_reason(w::FrameError::UnsupportedVersion),
            w::RejectReason::UnsupportedVersion);
  EXPECT_EQ(w::to_reject_reason(w::FrameError::UnknownType), w::RejectReason::UnknownMsgType);
  EXPECT_EQ(w::to_reject_reason(w::FrameError::BadFlags), w::RejectReason::BadFlags);
  EXPECT_EQ(w::to_reject_reason(w::FrameError::BadPayloadLength),
            w::RejectReason::BadPayloadLength);
  EXPECT_EQ(w::to_reject_reason(w::FrameError::FrameTooLarge), w::RejectReason::FrameTooLarge);
}

// ===================================================================
// Round trips: decode(encode(request)) and back, over the framer.
// ===================================================================

TEST(WireRoundTrip, RequestFramesThroughExtractAndDecode) {
  std::string buffer =
      new_frame(100, 1, 10050, 200, 0) + cancel_frame(101, 42) + new_frame(102, 2, 99, 7, 1);
  const w::FrameExtraction framed = w::extract_frames(buffer);
  ASSERT_EQ(framed.frames.size(), 3U);
  EXPECT_TRUE(buffer.empty());

  EXPECT_EQ(
      command_as<NewCommand>(w::decode_payload(framed.frames[0].msg_type, framed.frames[0].payload))
          .price,
      10050);
  EXPECT_EQ(command_as<CancelCommand>(
                w::decode_payload(framed.frames[1].msg_type, framed.frames[1].payload))
                .order_id,
            42U);
  EXPECT_EQ(
      command_as<NewCommand>(w::decode_payload(framed.frames[2].msg_type, framed.frames[2].payload))
          .side,
      Side::Sell);
}

} // namespace
