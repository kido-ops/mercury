#include <cstddef>
#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

#include "mercury/gateway/server_config.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"
#include "support/binary_protocol.hpp"
#include "support/blocking_client.hpp"
#include "support/book_testing.hpp"
#include "support/loopback_fixture.hpp"

#include <gtest/gtest.h>

// The real server over an ephemeral 127.0.0.1 port, speaking the v1 binary
// protocol. Frames are built and parsed by support/binary_protocol.hpp, which
// does not use the production codec, so these are genuine end-to-end checks.
// Synchronisation is by blocking request/response round trips - no sleeps.

namespace {

using mercury::InstrumentId;
using mercury::MatchingEngine;
using mercury::OrderId;
using mercury::Price;
using mercury::Quantity;
using mercury::Side;
using mercury::gateway::ServerConfig;
using mercury::gateway::test_support::BlockingClient;
using mercury::gateway::test_support::LoopbackServer;
namespace proto = mercury::gateway::test_support::proto;
namespace ts = mercury::test_support;

proto::ParsedFrame terminal_of(const std::vector<proto::ParsedFrame>& frames) {
  EXPECT_FALSE(frames.empty());
  return frames.back();
}

// --- basic request types --------------------------------------------------

TEST(ServerLoopbackTest, BinaryNewThatRests) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_frame(proto::kTypeNew, 1001, proto::new_payload(1, 10050, 100, proto::kSideBuy));
  const std::vector<proto::ParsedFrame> reply = client.read_exchange(1001);

  ASSERT_EQ(reply.size(), 1U);
  const proto::ParsedFrame& ack = reply.front();
  EXPECT_EQ(ack.msg_type, proto::kTypeAck);
  EXPECT_EQ(ack.correlation_id, 1001U);
  EXPECT_EQ(ack.ack_order_id(), 1U);
  EXPECT_EQ(ack.ack_status(), proto::kStatusRested);
  EXPECT_EQ(ack.ack_filled_qty(), 0);
  EXPECT_EQ(ack.ack_resting_qty(), 100);

  client.close();
  server.stop();
  EXPECT_TRUE(server.engine().book().contains(OrderId{1}));
}

TEST(ServerLoopbackTest, CrossingNewProducesExecutionThenAck) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, proto::kSideSell));
  ASSERT_EQ(terminal_of(client.read_exchange(1)).ack_status(), proto::kStatusRested);

  client.send_frame(proto::kTypeNew, 2, proto::new_payload(2, 100, 10, proto::kSideBuy));
  const std::vector<proto::ParsedFrame> reply = client.read_exchange(2);

  ASSERT_EQ(reply.size(), 2U);
  const proto::ParsedFrame& exec = reply[0];
  EXPECT_EQ(exec.msg_type, proto::kTypeExecution);
  EXPECT_EQ(exec.correlation_id, 2U);
  EXPECT_EQ(exec.exec_maker_id(), 1U);
  EXPECT_EQ(exec.exec_taker_id(), 2U);
  EXPECT_EQ(exec.exec_price(), 100);
  EXPECT_EQ(exec.exec_quantity(), 10);
  EXPECT_EQ(exec.exec_aggressor_side(), proto::kSideBuy);

  const proto::ParsedFrame& ack = reply[1];
  EXPECT_EQ(ack.msg_type, proto::kTypeAck);
  EXPECT_EQ(ack.ack_status(), proto::kStatusFilled);
  EXPECT_EQ(ack.ack_filled_qty(), 10);
  EXPECT_EQ(ack.ack_resting_qty(), 0);

  server.stop();
  EXPECT_TRUE(server.engine().book().empty());
}

TEST(ServerLoopbackTest, CancelRestingAndCancelUnknown) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_frame(proto::kTypeNew, 1, proto::new_payload(7, 100, 10, proto::kSideBuy));
  client.read_exchange(1);

  client.send_frame(proto::kTypeCancel, 2, proto::cancel_payload(7));
  const proto::ParsedFrame cancelled = terminal_of(client.read_exchange(2));
  EXPECT_EQ(cancelled.msg_type, proto::kTypeAck);
  EXPECT_EQ(cancelled.ack_status(), proto::kStatusCancelled);
  EXPECT_EQ(cancelled.ack_order_id(), 7U);

  client.send_frame(proto::kTypeCancel, 3, proto::cancel_payload(999));
  const proto::ParsedFrame missing = terminal_of(client.read_exchange(3));
  EXPECT_EQ(missing.msg_type, proto::kTypeAck); // NOT_FOUND is an ACK, not a REJECT
  EXPECT_EQ(missing.ack_status(), proto::kStatusNotFound);

  server.stop();
  EXPECT_TRUE(server.engine().book().empty());
}

TEST(ServerLoopbackTest, ReplaceDownsizeAndReplaceUnknown) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, proto::kSideBuy));
  client.read_exchange(1);

  client.send_frame(proto::kTypeReplace, 2, proto::replace_payload(1, 100, 4));
  const proto::ParsedFrame replaced = terminal_of(client.read_exchange(2));
  EXPECT_EQ(replaced.msg_type, proto::kTypeAck);
  EXPECT_EQ(replaced.ack_status(), proto::kStatusRested);
  EXPECT_EQ(replaced.ack_resting_qty(), 4);

  client.send_frame(proto::kTypeReplace, 3, proto::replace_payload(42, 100, 5));
  const proto::ParsedFrame missing = terminal_of(client.read_exchange(3));
  EXPECT_EQ(missing.msg_type, proto::kTypeAck);
  EXPECT_EQ(missing.ack_status(), proto::kStatusNotFound);

  server.stop();
  ts::ExpectBookInvariants(server.engine().book());
}

TEST(ServerLoopbackTest, ReplacePriceMoveThatCrosses) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, proto::kSideSell));
  client.read_exchange(1);
  client.send_frame(proto::kTypeNew, 2, proto::new_payload(2, 90, 10, proto::kSideBuy));
  client.read_exchange(2);

  client.send_frame(proto::kTypeReplace, 3, proto::replace_payload(2, 100, 10));
  const std::vector<proto::ParsedFrame> reply = client.read_exchange(3);
  ASSERT_EQ(reply.size(), 2U);
  EXPECT_EQ(reply[0].msg_type, proto::kTypeExecution);
  EXPECT_EQ(reply[0].exec_maker_id(), 1U);
  EXPECT_EQ(reply[0].exec_taker_id(), 2U);
  EXPECT_EQ(reply[0].exec_price(), 100);
  EXPECT_EQ(reply[1].msg_type, proto::kTypeAck);
  EXPECT_EQ(reply[1].ack_status(), proto::kStatusFilled);

  server.stop();
  ts::ExpectBookInvariants(server.engine().book());
}

// --- business rejects: connection stays open -----------------------------

TEST(ServerLoopbackTest, DuplicateIdIsBusinessRejectThenConnectionContinues) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, proto::kSideBuy));
  EXPECT_EQ(terminal_of(client.read_exchange(1)).ack_status(), proto::kStatusRested);

  client.send_frame(proto::kTypeNew, 2, proto::new_payload(1, 101, 5, proto::kSideBuy));
  const proto::ParsedFrame reject = terminal_of(client.read_exchange(2));
  EXPECT_EQ(reject.msg_type, proto::kTypeReject);
  EXPECT_EQ(reject.reject_category(), proto::kCategoryBusiness);
  EXPECT_EQ(reject.reject_reason(), proto::kReasonDuplicateId);

  // The connection is still open: the next request/response round trip succeeds.
  client.send_frame(proto::kTypeNew, 3, proto::new_payload(2, 100, 10, proto::kSideBuy));
  EXPECT_EQ(terminal_of(client.read_exchange(3)).ack_status(), proto::kStatusRested);

  server.stop();
}

TEST(ServerLoopbackTest, DomainInvalidValueIsBusinessRejectThenContinues) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_frame(proto::kTypeNew, 1, proto::new_payload(1, 0, 10, proto::kSideBuy)); // price 0
  const proto::ParsedFrame reject = terminal_of(client.read_exchange(1));
  EXPECT_EQ(reject.msg_type, proto::kTypeReject);
  EXPECT_EQ(reject.reject_category(), proto::kCategoryBusiness);
  EXPECT_EQ(reject.reject_reason(), proto::kReasonInvalidOrder);

  // Still open: the next round trip succeeds.
  client.send_frame(proto::kTypeNew, 2, proto::new_payload(1, 100, 10, proto::kSideBuy));
  EXPECT_EQ(terminal_of(client.read_exchange(2)).ack_status(), proto::kStatusRested);

  server.stop();
}

// --- fragmentation and batching ----------------------------------------

TEST(ServerLoopbackTest, OneByteAtATime) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_frame_fragmented(proto::kTypeNew, 55,
                               proto::new_payload(1, 100, 10, proto::kSideBuy));
  EXPECT_EQ(terminal_of(client.read_exchange(55)).ack_status(), proto::kStatusRested);

  server.stop();
}

TEST(ServerLoopbackTest, HeaderThenPayloadInSeparateWrites) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  const std::string whole =
      proto::frame(proto::kTypeNew, 77, proto::new_payload(1, 100, 10, proto::kSideBuy));
  client.send(whole.substr(0, 6));   // partial header
  client.send(whole.substr(6, 6));   // rest of header
  client.send(whole.substr(12, 10)); // partial payload
  client.send(whole.substr(22));     // rest of payload
  EXPECT_EQ(terminal_of(client.read_exchange(77)).ack_status(), proto::kStatusRested);

  server.stop();
}

TEST(ServerLoopbackTest, ManyFramesInOneWriteComeBackInOrder) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  std::string batch;
  for (std::uint32_t i = 1; i <= 100; ++i) {
    batch +=
        proto::frame(proto::kTypeNew, i,
                     proto::new_payload(i, 100 + static_cast<std::int64_t>(i), 1, proto::kSideBuy));
  }
  client.send(batch);

  for (std::uint32_t i = 1; i <= 100; ++i) {
    const proto::ParsedFrame ack = terminal_of(client.read_exchange(i));
    EXPECT_EQ(ack.correlation_id, i);
    EXPECT_EQ(ack.ack_order_id(), i);
    EXPECT_EQ(ack.ack_status(), proto::kStatusRested);
  }

  server.stop();
  EXPECT_EQ(server.engine().book().order_count(), 100U);
}

TEST(ServerLoopbackTest, CompleteFramePlusPartialNextInOneWrite) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  const std::string first =
      proto::frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, proto::kSideBuy));
  const std::string second =
      proto::frame(proto::kTypeNew, 2, proto::new_payload(2, 101, 10, proto::kSideBuy));

  client.send(first + second.substr(0, 8)); // whole first + partial second
  EXPECT_EQ(terminal_of(client.read_exchange(1)).ack_status(), proto::kStatusRested);

  client.send(second.substr(8)); // finish the second
  EXPECT_EQ(terminal_of(client.read_exchange(2)).ack_status(), proto::kStatusRested);

  server.stop();
  EXPECT_EQ(server.engine().book().order_count(), 2U);
}

// --- protocol errors: reject then close --------------------------------

void expect_protocol_reject_then_close(const ServerConfig& config, const std::string& frame_bytes,
                                       std::uint8_t expected_reason) {
  LoopbackServer server{config};
  BlockingClient client{server.port()};

  client.send(frame_bytes);
  const proto::ParsedFrame reject = client.read_frame();
  EXPECT_EQ(reject.msg_type, proto::kTypeReject);
  EXPECT_EQ(reject.reject_category(), proto::kCategoryProtocol);
  EXPECT_EQ(reject.reject_reason(), expected_reason);
  EXPECT_TRUE(client.at_eof()); // server closed after flushing the reject

  server.stop();
}

ServerConfig quiet_config() {
  ServerConfig config;
  config.port = 0;
  config.verbose = false;
  return config;
}

TEST(ServerLoopbackTest, UnsupportedVersionRejectThenClose) {
  std::string frame = proto::frame(proto::kTypeNew, 9, proto::new_payload(1, 100, 10, 0));
  frame[0] = 0x02;
  expect_protocol_reject_then_close(quiet_config(), frame, proto::kReasonUnsupportedVersion);
}

TEST(ServerLoopbackTest, UnknownTypeRejectThenClose) {
  std::string frame = proto::frame(0x77, 9, proto::cancel_payload(1));
  expect_protocol_reject_then_close(quiet_config(), frame, proto::kReasonUnknownMsgType);
}

TEST(ServerLoopbackTest, BadPayloadLengthRejectThenClose) {
  // A NEW header declaring 24 payload bytes (REPLACE's size) then 24 bytes.
  const std::string frame =
      proto::frame_declared_len(proto::kTypeNew, 9, 24, std::string(24, '\0'));
  expect_protocol_reject_then_close(quiet_config(), frame, proto::kReasonBadPayloadLength);
}

TEST(ServerLoopbackTest, OversizedInboundPayloadRejectThenClose) {
  // payload_len = 33 (EXECUTION's size) must be unreachable inbound.
  const std::string frame =
      proto::frame_declared_len(proto::kTypeNew, 9, 33, std::string(33, '\0'));
  expect_protocol_reject_then_close(quiet_config(), frame, proto::kReasonFrameTooLarge);
}

TEST(ServerLoopbackTest, NonZeroFlagsRejectThenClose) {
  std::string frame =
      proto::frame(proto::kTypeNew, 9, proto::new_payload(1, 100, 10, 0), proto::kVersion, 0x0001);
  expect_protocol_reject_then_close(quiet_config(), frame, proto::kReasonBadFlags);
}

TEST(ServerLoopbackTest, MalformedSideRejectThenClose) {
  const std::string frame =
      proto::frame(proto::kTypeNew, 9, proto::new_payload(1, 100, 10, /*side=*/0x05));
  expect_protocol_reject_then_close(quiet_config(), frame, proto::kReasonMalformedEnum);
}

TEST(ServerLoopbackTest, GoodFrameThenBadHeaderInOneWrite) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  std::string good = proto::frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, 0));
  std::string bad = proto::frame(proto::kTypeCancel, 2, proto::cancel_payload(1));
  bad[0] = 0x09; // unsupported version
  client.send(good + bad);

  EXPECT_EQ(terminal_of(client.read_exchange(1)).ack_status(), proto::kStatusRested);
  const proto::ParsedFrame reject = client.read_frame();
  EXPECT_EQ(reject.msg_type, proto::kTypeReject);
  EXPECT_EQ(reject.reject_reason(), proto::kReasonUnsupportedVersion);
  EXPECT_TRUE(client.at_eof());

  server.stop();
}

// --- lifecycle --------------------------------------------------------

TEST(ServerLoopbackTest, EngineStateSurvivesDisconnectAndReconnect) {
  LoopbackServer server;
  {
    BlockingClient a{server.port()};
    a.send_frame(proto::kTypeNew, 1, proto::new_payload(7, 100, 10, proto::kSideBuy));
    EXPECT_EQ(terminal_of(a.read_exchange(1)).ack_status(), proto::kStatusRested);
    a.close();
  }

  BlockingClient b{server.port()};
  b.send_frame(proto::kTypeCancel, 2, proto::cancel_payload(7));
  EXPECT_EQ(terminal_of(b.read_exchange(2)).ack_status(), proto::kStatusCancelled);

  server.stop();
  EXPECT_TRUE(server.engine().book().empty());
}

TEST(ServerLoopbackTest, CleanShutdownWhileClientConnected) {
  LoopbackServer server;
  BlockingClient client{server.port()};
  client.send_frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, proto::kSideBuy));
  EXPECT_EQ(terminal_of(client.read_exchange(1)).ack_status(), proto::kStatusRested);

  server.stop(); // returns only after the io thread has joined
  EXPECT_TRUE(client.at_eof());
}

// --- multiple clients ----------------------------------------------

TEST(ServerLoopbackTest, TwoClientsFullySerializedGivesDeterministicBook) {
  LoopbackServer server;
  {
    BlockingClient c1{server.port()};
    c1.send_frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, proto::kSideSell));
    c1.read_exchange(1);
    c1.send_frame(proto::kTypeNew, 2, proto::new_payload(2, 101, 10, proto::kSideSell));
    c1.read_exchange(2);
    c1.close();
  }
  {
    BlockingClient c2{server.port()};
    c2.send_frame(proto::kTypeNew, 3, proto::new_payload(3, 100, 15, proto::kSideBuy));
    const std::vector<proto::ParsedFrame> reply = c2.read_exchange(3);
    ASSERT_EQ(reply.size(), 2U);
    EXPECT_EQ(reply[0].msg_type, proto::kTypeExecution);
    EXPECT_EQ(reply[0].exec_quantity(), 10);
    EXPECT_EQ(reply[1].ack_status(), proto::kStatusPartiallyFilled);
    EXPECT_EQ(reply[1].ack_filled_qty(), 10);
    EXPECT_EQ(reply[1].ack_resting_qty(), 5);
    c2.send_frame(proto::kTypeCancel, 4, proto::cancel_payload(2));
    EXPECT_EQ(terminal_of(c2.read_exchange(4)).ack_status(), proto::kStatusCancelled);
    c2.close();
  }

  server.stop();

  MatchingEngine reference{InstrumentId{1}};
  reference.process(
      mercury::Order{OrderId{1}, InstrumentId{1}, Side::Sell, Price{100}, Quantity{10}});
  reference.process(
      mercury::Order{OrderId{2}, InstrumentId{1}, Side::Sell, Price{101}, Quantity{10}});
  reference.process(
      mercury::Order{OrderId{3}, InstrumentId{1}, Side::Buy, Price{100}, Quantity{15}});
  (void)reference.cancel(OrderId{2});

  EXPECT_EQ(ts::describe(server.engine().book()), ts::describe(reference.book()));
}

TEST(ServerLoopbackTest, ThreeInterleavedClientsPreserveInvariants) {
  LoopbackServer server;
  BlockingClient a{server.port()};
  BlockingClient b{server.port()};
  BlockingClient c{server.port()};

  a.send_frame(proto::kTypeNew, 1, proto::new_payload(1, 100, 10, proto::kSideBuy));
  b.send_frame(proto::kTypeNew, 2, proto::new_payload(2, 100, 10, proto::kSideBuy));
  c.send_frame(proto::kTypeNew, 3, proto::new_payload(3, 200, 10, proto::kSideSell));
  EXPECT_EQ(terminal_of(a.read_exchange(1)).ack_status(), proto::kStatusRested);
  EXPECT_EQ(terminal_of(b.read_exchange(2)).ack_status(), proto::kStatusRested);
  EXPECT_EQ(terminal_of(c.read_exchange(3)).ack_status(), proto::kStatusRested);

  a.send_frame(proto::kTypeNew, 4, proto::new_payload(4, 201, 5, proto::kSideSell));
  b.send_frame(proto::kTypeCancel, 5, proto::cancel_payload(1));
  c.send_frame(proto::kTypeNew, 6, proto::new_payload(5, 99, 7, proto::kSideBuy));
  EXPECT_EQ(terminal_of(a.read_exchange(4)).ack_status(), proto::kStatusRested);
  EXPECT_EQ(terminal_of(b.read_exchange(5)).ack_status(), proto::kStatusCancelled);
  EXPECT_EQ(terminal_of(c.read_exchange(6)).ack_status(), proto::kStatusRested);

  server.stop();

  const MatchingEngine& engine = server.engine();
  ts::ExpectBookInvariants(engine.book());
  EXPECT_EQ(engine.book().order_count(), 4U);
  EXPECT_FALSE(engine.book().contains(OrderId{1}));
  EXPECT_TRUE(engine.book().contains(OrderId{2}));
  EXPECT_TRUE(engine.book().contains(OrderId{5}));
}

// --- backpressure ---------------------------------------------------

TEST(ServerLoopbackTest, ResponseBacklogCapDisconnectsASlowConsumer) {
  ServerConfig config = quiet_config();
  config.max_write_queue_bytes = 120; // a few ACK frames (37 bytes each)
  LoopbackServer server{config};
  BlockingClient client{server.port()};

  // One packet of many requests: the server frames and dispatches the whole
  // batch before any write completes, so queued response bytes exceed the cap
  // deterministically and the session is closed.
  std::string batch;
  for (std::uint32_t i = 1; i <= 40; ++i) {
    batch += proto::frame(proto::kTypeCancel, i, proto::cancel_payload(999));
  }
  client.send(batch);

  std::size_t frames_read = 0;
  for (;;) {
    if (client.at_eof()) {
      break;
    }
    try {
      client.read_frame();
      ++frames_read;
    } catch (const std::system_error&) {
      break;
    }
  }
  EXPECT_LT(frames_read, 40U); // it did NOT answer all 40 before closing
  server.stop();
}

} // namespace
