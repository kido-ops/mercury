#include <cstdint>
#include <string>
#include <vector>

#include "mercury/gateway/server_config.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/types.hpp"
#include "support/blocking_client.hpp"
#include "support/book_testing.hpp"
#include "support/loopback_fixture.hpp"

#include <gtest/gtest.h>

namespace {

using mercury::InstrumentId;
using mercury::MatchingEngine;
using mercury::OrderId;
using mercury::Price;
using mercury::gateway::ServerConfig;
using mercury::gateway::test_support::BlockingClient;
using mercury::gateway::test_support::LoopbackServer;
namespace ts = mercury::test_support;

// --- single connection --------------------------------------------------

TEST(ServerLoopbackTest, SingleNewThatRests) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send("NEW 1 BUY 10050 100\n");
  EXPECT_EQ(client.read_line(), "OK NEW 1 RESTING 100");

  client.close();
  server.stop();
  EXPECT_TRUE(server.engine().book().contains(OrderId{1}));
}

TEST(ServerLoopbackTest, SequentialCommandsOnOneConnectionIncludingACross) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send("NEW 1 SELL 100 10\n");
  EXPECT_EQ(client.read_line(), "OK NEW 1 RESTING 10");

  client.send("NEW 2 BUY 100 10\n");
  EXPECT_EQ(client.read_line(), "FILL 1 2 100 10");
  EXPECT_EQ(client.read_line(), "OK NEW 2 FILLED 10");

  client.send("CANCEL 1\n");
  EXPECT_EQ(client.read_line(), "OK CANCEL 1 NOTFOUND"); // 1 was fully filled

  server.stop();
  EXPECT_TRUE(server.engine().book().empty());
}

TEST(ServerLoopbackTest, ManyCommandsInOneWriteComeBackInOrder) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  std::string batch;
  for (int i = 1; i <= 100; ++i) {
    batch += "NEW " + std::to_string(i) + " BUY " + std::to_string(100 + i) + " 1\n";
  }
  client.send(batch);

  for (int i = 1; i <= 100; ++i) {
    EXPECT_EQ(client.read_line(), "OK NEW " + std::to_string(i) + " RESTING 1");
  }

  server.stop();
  EXPECT_EQ(server.engine().book().order_count(), 100U);
}

TEST(ServerLoopbackTest, FragmentedSendStillYieldsOneResponse) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send_fragmented("NEW 1 BUY 100 10\n"); // one byte per write
  EXPECT_EQ(client.read_line(), "OK NEW 1 RESTING 10");

  server.stop();
}

TEST(ServerLoopbackTest, MalformedCommandKeepsConnectionOpen) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send("NEW garbage\nCANCEL 1\nFROB\n");
  EXPECT_EQ(client.read_line(), "ERR wrong_arity NEW");
  EXPECT_EQ(client.read_line(), "OK CANCEL 1 NOTFOUND");
  EXPECT_EQ(client.read_line(), "ERR unknown_verb FROB");

  // Still usable.
  client.send("NEW 5 BUY 100 10\n");
  EXPECT_EQ(client.read_line(), "OK NEW 5 RESTING 10");

  server.stop();
}

TEST(ServerLoopbackTest, DomainInvalidInputIsAnErrorNotADisconnect) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send("NEW 1 BUY 0 10\n"); // price 0 rejected by Price's constructor
  EXPECT_EQ(client.read_line().substr(0, 17), "ERR invalid_order");

  client.send("NEW 1 BUY 100 10\n");
  EXPECT_EQ(client.read_line(), "OK NEW 1 RESTING 10");

  server.stop();
}

TEST(ServerLoopbackTest, OverlongLineIsRejectedAndConnectionClosed) {
  ServerConfig config;
  config.port = 0;
  config.verbose = false;
  config.max_line_bytes = 64;
  LoopbackServer server{config};
  BlockingClient client{server.port()};

  client.send(std::string(200, 'x') + "\n");
  EXPECT_EQ(client.read_line(), "ERR line_too_long");
  EXPECT_TRUE(client.at_eof()); // server closed after flushing the error

  server.stop();
}

TEST(ServerLoopbackTest, ResponseBacklogCapDisconnectsASlowConsumer) {
  ServerConfig config;
  config.port = 0;
  config.verbose = false;
  config.max_write_queue_bytes = 100; // a few "OK CANCEL 999 NOTFOUND\n" lines
  LoopbackServer server{config};
  BlockingClient client{server.port()};

  // One packet of many commands: the server frames and dispatches the whole
  // batch before any write completes, so the queued-response bytes exceed the
  // cap deterministically and the session is closed.
  std::string batch;
  for (int i = 0; i < 20; ++i) {
    batch += "CANCEL 999\n";
  }
  client.send(batch);

  // Some replies may arrive before the cap trips; then the socket is closed.
  std::string all;
  for (;;) {
    if (client.at_eof()) {
      break;
    }
    all += client.read_line();
    all += '\n';
  }
  EXPECT_LT(all.size(), batch.size()); // it did NOT answer all 20
  server.stop();
}

// --- lifecycle -------------------------------------------------------

TEST(ServerLoopbackTest, EngineStateSurvivesDisconnectAndReconnect) {
  LoopbackServer server;

  {
    BlockingClient a{server.port()};
    a.send("NEW 7 BUY 100 10\n");
    EXPECT_EQ(a.read_line(), "OK NEW 7 RESTING 10");
    a.close(); // A goes away
  }

  BlockingClient b{server.port()};
  b.send("CANCEL 7\n");
  EXPECT_EQ(b.read_line(), "OK CANCEL 7 CANCELLED"); // the order outlived session A

  server.stop();
  EXPECT_TRUE(server.engine().book().empty());
}

TEST(ServerLoopbackTest, CleanShutdownWhileClientConnected) {
  LoopbackServer server;
  BlockingClient client{server.port()};
  client.send("NEW 1 BUY 100 10\n");
  EXPECT_EQ(client.read_line(), "OK NEW 1 RESTING 10");

  server.stop(); // returns only after the io thread has joined
  EXPECT_TRUE(client.at_eof());
}

TEST(ServerLoopbackTest, ExecutionCancelReplaceOverTheWire) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send("NEW 1 SELL 100 10\n");
  EXPECT_EQ(client.read_line(), "OK NEW 1 RESTING 10");
  client.send("NEW 2 SELL 101 10\n");
  EXPECT_EQ(client.read_line(), "OK NEW 2 RESTING 10");

  client.send("NEW 3 BUY 100 4\n"); // partial hit on id 1
  EXPECT_EQ(client.read_line(), "FILL 1 3 100 4");
  EXPECT_EQ(client.read_line(), "OK NEW 3 FILLED 4");

  client.send("REPLACE 1 101 6\n"); // move id 1 to 101: still no cross (asks only)
  EXPECT_EQ(client.read_line(), "OK REPLACE 1 REPLACED RESTING 6");

  client.send("CANCEL 2\n");
  EXPECT_EQ(client.read_line(), "OK CANCEL 2 CANCELLED");

  server.stop();
  ts::ExpectBookInvariants(server.engine().book());
}

TEST(ServerLoopbackTest, DuplicateIdOverTheWire) {
  LoopbackServer server;
  BlockingClient client{server.port()};

  client.send("NEW 1 BUY 100 10\n");
  EXPECT_EQ(client.read_line(), "OK NEW 1 RESTING 10");
  client.send("NEW 1 BUY 101 5\n");
  EXPECT_EQ(client.read_line(), "ERR duplicate_id 1");

  server.stop();
}

// --- multiple clients ---------------------------------------------

TEST(ServerLoopbackTest, TwoClientsFullySerializedGivesDeterministicBook) {
  LoopbackServer server;

  // Client 1 completes its whole batch (send + drain replies) before client 2
  // starts, so the engine sees an exactly-defined command order.
  {
    BlockingClient c1{server.port()};
    c1.send("NEW 1 SELL 100 10\nNEW 2 SELL 101 10\n");
    c1.read_lines(2);
    c1.close();
  }
  {
    BlockingClient c2{server.port()};
    c2.send("NEW 3 BUY 100 15\nCANCEL 2\n");
    const std::vector<std::string> replies = c2.read_lines(3);
    EXPECT_EQ(replies[0], "FILL 1 3 100 10");
    EXPECT_EQ(replies[1], "OK NEW 3 PARTIAL 10 RESTING 5");
    EXPECT_EQ(replies[2], "OK CANCEL 2 CANCELLED");
    c2.close();
  }

  server.stop();

  // Independent reference: the same commands, in the same order, on a bare engine.
  MatchingEngine reference{InstrumentId{1}};
  reference.process(mercury::Order{OrderId{1}, InstrumentId{1}, mercury::Side::Sell, Price{100},
                                   mercury::Quantity{10}});
  reference.process(mercury::Order{OrderId{2}, InstrumentId{1}, mercury::Side::Sell, Price{101},
                                   mercury::Quantity{10}});
  reference.process(mercury::Order{OrderId{3}, InstrumentId{1}, mercury::Side::Buy, Price{100},
                                   mercury::Quantity{15}});
  (void)reference.cancel(OrderId{2});

  EXPECT_EQ(ts::describe(server.engine().book()), ts::describe(reference.book()));
}

TEST(ServerLoopbackTest, ThreeInterleavedClientsPreserveInvariantsAndConservation) {
  LoopbackServer server;
  BlockingClient a{server.port()};
  BlockingClient b{server.port()};
  BlockingClient c{server.port()};

  // Round-robin a handful of resting orders across three connections. Exact
  // interleaving is up to the OS, so we assert only interleaving-independent
  // properties.
  a.send("NEW 1 BUY 100 10\n");
  b.send("NEW 2 BUY 100 10\n");
  c.send("NEW 3 SELL 200 10\n");
  EXPECT_EQ(a.read_line(), "OK NEW 1 RESTING 10");
  EXPECT_EQ(b.read_line(), "OK NEW 2 RESTING 10");
  EXPECT_EQ(c.read_line(), "OK NEW 3 RESTING 10");

  a.send("NEW 4 SELL 201 5\n");
  b.send("CANCEL 1\n");
  c.send("NEW 5 BUY 99 7\n");
  EXPECT_EQ(a.read_line(), "OK NEW 4 RESTING 5");
  EXPECT_EQ(b.read_line(), "OK CANCEL 1 CANCELLED");
  EXPECT_EQ(c.read_line(), "OK NEW 5 RESTING 7");

  server.stop();

  const MatchingEngine& engine = server.engine();
  ts::ExpectBookInvariants(engine.book());
  // No crossing was possible (bids <= 100, asks >= 200), so every survivor rests:
  // ids 2, 3, 4, 5 present; id 1 cancelled.
  EXPECT_EQ(engine.book().order_count(), 4U);
  EXPECT_FALSE(engine.book().contains(OrderId{1}));
  EXPECT_TRUE(engine.book().contains(OrderId{2}));
  EXPECT_TRUE(engine.book().contains(OrderId{3}));
  EXPECT_TRUE(engine.book().contains(OrderId{4}));
  EXPECT_TRUE(engine.book().contains(OrderId{5}));
}

} // namespace
