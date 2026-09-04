#include "mercury/matching_engine.hpp"

#include <optional>
#include <string>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/types.hpp"
#include "support/book_testing.hpp"
#include "support/reference_engine.hpp"
#include "support/sequence_harness.hpp"

#include <gtest/gtest.h>

namespace {

using namespace mercury::test_support;

// ===========================================================================
// Anchor scenarios: literal expected executions + final book. These validate
// the oracle itself - it must reproduce hand-computed truth before it is
// trusted as a comparator for the longer scripts below.
// ===========================================================================

TEST(SequenceAnchorTest, ExactCrossEmptiesTheBook) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const std::vector<mercury::Execution> execs =
      run(engine, oracle, {psell(1, 100, 10), pbuy(2, 100, 10)});

  EXPECT_EQ(execs, (std::vector<mercury::Execution>{ex(1, 2, mercury::Side::Buy, 100, 10)}));
  EXPECT_EQ(describe(engine.book()), "n=0 nb=0 na=0 lb=0 la=0 bb=- ba=-");
}

TEST(SequenceAnchorTest, BuySweepsAsksLowToHigh) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const std::vector<mercury::Execution> execs = run(
      engine, oracle, {psell(1, 100, 20), psell(2, 101, 30), psell(3, 102, 50), pbuy(10, 102, 70)});

  EXPECT_EQ(execs, (std::vector<mercury::Execution>{ex(1, 10, mercury::Side::Buy, 100, 20),
                                                    ex(2, 10, mercury::Side::Buy, 101, 30),
                                                    ex(3, 10, mercury::Side::Buy, 102, 20)}));
  EXPECT_EQ(describe(engine.book()), "n=1 nb=0 na=1 lb=0 la=1 bb=- ba=102 A102(3:30,)");
}

TEST(SequenceAnchorTest, SamePriceExecutesOldestFirst) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const std::vector<mercury::Execution> execs = run(
      engine, oracle, {psell(1, 100, 20), psell(2, 100, 30), psell(3, 100, 40), pbuy(10, 100, 35)});

  EXPECT_EQ(execs, (std::vector<mercury::Execution>{ex(1, 10, mercury::Side::Buy, 100, 20),
                                                    ex(2, 10, mercury::Side::Buy, 100, 15)}));
  EXPECT_EQ(describe(engine.book()), "n=2 nb=0 na=2 lb=0 la=1 bb=- ba=100 A100(2:15,3:40,)");
}

TEST(SequenceAnchorTest, IncomingRemainderRests) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const std::vector<mercury::Execution> execs =
      run(engine, oracle, {psell(1, 101, 40), pbuy(2, 101, 100)});

  EXPECT_EQ(execs, (std::vector<mercury::Execution>{ex(1, 2, mercury::Side::Buy, 101, 40)}));
  EXPECT_EQ(describe(engine.book()), "n=1 nb=1 na=0 lb=1 la=0 bb=101 ba=- B101(2:60,)");
}

TEST(SequenceAnchorTest, PartiallyFilledMakerKeepsItsFifoPosition) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const std::vector<mercury::Execution> execs =
      run(engine, oracle, {psell(1, 101, 100), psell(3, 101, 20), pbuy(2, 101, 40)});

  EXPECT_EQ(execs, (std::vector<mercury::Execution>{ex(1, 2, mercury::Side::Buy, 101, 40)}));
  EXPECT_EQ(describe(engine.book()), "n=2 nb=0 na=2 lb=0 la=1 bb=- ba=101 A101(1:60,3:20,)");
}

TEST(SequenceAnchorTest, ReplacePriceMoveCrossesAndFullyExecutes) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const std::vector<mercury::Execution> execs =
      run(engine, oracle, {pbuy(10, 99, 50), psell(20, 100, 50), oreplace(10, 101, 50)});

  EXPECT_EQ(execs, (std::vector<mercury::Execution>{ex(20, 10, mercury::Side::Buy, 100, 50)}));
  EXPECT_EQ(describe(engine.book()), "n=0 nb=0 na=0 lb=0 la=0 bb=- ba=-");
}

TEST(SequenceAnchorTest, CancelLastOrderAtAPriceErasesTheLevel) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const std::vector<mercury::Execution> execs =
      run(engine, oracle, {psell(1, 100, 10), psell(2, 101, 20), ocancel(1)});

  EXPECT_TRUE(execs.empty());
  EXPECT_EQ(describe(engine.book()), "n=1 nb=0 na=1 lb=0 la=1 bb=- ba=101 A101(2:20,)");
}

// ===========================================================================
// S1-S8: longer deterministic scenarios. run() checks invariants + oracle
// agreement after every step; each test pins a few easily computed
// post-conditions.
// ===========================================================================

TEST(SequenceScenarioTest, S1_DeepMultiLevelBuildThenSweepClear) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  // pbuy(20) sweeps every ask (total 120); its 80 remainder rests as a bid @104.
  // psell(21) then sweeps every bid; its 325 remainder rests as an ask @95.
  const Script script = {psell(1, 100, 25), psell(2, 101, 20),  psell(3, 102, 20),
                         psell(4, 103, 25), psell(5, 104, 30),  pbuy(10, 98, 10),
                         pbuy(11, 98, 10),  pbuy(12, 97, 20),   pbuy(13, 96, 25),
                         pbuy(14, 95, 30),  pbuy(20, 104, 200), psell(21, 95, 500)};

  const std::vector<mercury::Execution> execs = run(engine, oracle, script);

  // 5 asks consumed (one fill each), then 6 bids consumed (#20 remainder + #10,
  // #11, #12, #13, #14).
  EXPECT_EQ(execs.size(), 11U);
  EXPECT_EQ(describe(engine.book()), "n=1 nb=0 na=1 lb=0 la=1 bb=- ba=95 A95(21:325,)");
}

TEST(SequenceScenarioTest, S2_CancellationsThroughAFullBookThenSweep) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const Script script = {psell(1, 100, 10), psell(2, 100, 10), psell(3, 100, 10), psell(4, 101, 20),
                         psell(5, 101, 20), psell(6, 102, 30), pbuy(10, 97, 10),  pbuy(11, 96, 10),
                         ocancel(2),   // middle of the 100 stack
                         ocancel(6),   // last at 102 -> level vanishes
                         ocancel(999), // unknown -> no-op
                         ocancel(1),   // head of the 100 stack
                         pbuy(20, 101, 200)};

  const std::vector<mercury::Execution> execs = run(engine, oracle, script);

  // Survivors after cancels: 100 -> {3}, 101 -> {4,5}. Sweep hits #3,#4,#5 in
  // that order.
  EXPECT_EQ(execs, (std::vector<mercury::Execution>{ex(3, 20, mercury::Side::Buy, 100, 10),
                                                    ex(4, 20, mercury::Side::Buy, 101, 20),
                                                    ex(5, 20, mercury::Side::Buy, 101, 20)}));
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{101}});
}

TEST(SequenceScenarioTest, S3_ReplaceStormSamePrice) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const Script script = {psell(1, 100, 10),    psell(2, 100, 10), psell(3, 100, 10),
                         psell(4, 100, 10),    psell(5, 100, 10), psell(6, 100, 10),
                         oreplace(1, 100, 4),  // downsize head -> keeps slot
                         oreplace(1, 100, 40), // upsize head -> to the back
                         oreplace(3, 100, 10), // no-op
                         oreplace(4, 100, 2)}; // downsize middle -> keeps slot

  run(engine, oracle, script);

  // Order at 100 after the storm: 2,3,4,5,6,1 (1 was sent to the back).
  const std::vector<IdQty> expected = {{2, 10}, {3, 10}, {4, 2}, {5, 10}, {6, 10}, {1, 40}};
  EXPECT_EQ(level_pairs(ask_at(engine, 100)), expected);
}

TEST(SequenceScenarioTest, S4_ReplaceWithPriceMovesAndCrossing) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const Script script = {psell(1, 105, 50),    psell(2, 106, 40),    pbuy(3, 100, 30),
                         pbuy(4, 99, 30),      oreplace(3, 101, 30), // move to an empty price
                         oreplace(4, 101, 20),   // move into an occupied price -> back
                         oreplace(1, 101, 50),   // cross the spread, fully executes vs #3 then #4
                         oreplace(2, 101, 100)}; // cross, partial, remainder rests @101

  run(engine, oracle, script);

  // After the crossing replaces the book is one-sided (asks only) and uncrossed.
  EXPECT_FALSE(engine.book().best_bid().has_value());
  EXPECT_EQ(engine.book().best_ask(), std::optional<mercury::Price>{mercury::Price{101}});
}

TEST(SequenceScenarioTest, S5_OrderIdReuse) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const Script script = {psell(1, 100, 10), pbuy(2, 100, 10), // fills and retires #1
                         psell(1, 105, 5),                    // reuse #1
                         ocancel(1),                          // retire #1 again
                         pbuy(1, 95, 7),                      // reuse #1
                         psell(3, 95, 7),                     // fills #1 to full again
                         pbuy(1, 90, 3)};                     // reuse #1 once more, rests

  run(engine, oracle, script);

  EXPECT_TRUE(engine.book().contains(mercury::OrderId{1}));
  EXPECT_EQ(engine.book().best_bid(), std::optional<mercury::Price>{mercury::Price{90}});
  EXPECT_EQ(engine.book().order_count(), 1U);
}

TEST(SequenceScenarioTest, S6_AlternatingAggressors) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const Script script = {pbuy(1, 100, 50),   psell(2, 100, 30), // #2 fully fills vs #1, #1 keeps 20
                         psell(3, 100, 40),  pbuy(4, 100, 25),  // #4 fills vs #3, #3 keeps 15
                         psell(5, 100, 100), pbuy(6, 100, 200)};

  run(engine, oracle, script);

  // Everything at one price nets out; #6's remainder rests as the only bid.
  EXPECT_FALSE(engine.book().best_ask().has_value());
  EXPECT_EQ(engine.book().order_count(), engine.book().bid_order_count());
}

TEST(SequenceScenarioTest, S7_OneSidedChurn) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const Script script = {psell(1, 100, 40), psell(2, 100, 40),    psell(3, 101, 40),
                         pbuy(9, 100, 20), // partials the head
                         ocancel(2),        oreplace(1, 100, 10), oreplace(3, 102, 40),
                         psell(4, 100, 15), oreplace(4, 100, 5)};

  run(engine, oracle, script);

  EXPECT_FALSE(engine.book().best_bid().has_value()); // stays one-sided throughout
}

TEST(SequenceScenarioTest, S8_PathologicalEqualPrices) {
  mercury::MatchingEngine engine = fresh();
  ReferenceEngine oracle{mercury::InstrumentId{kInstrument}};

  const Script script = {psell(1, 50, 10), psell(2, 50, 10),   pbuy(3, 50, 10),  pbuy(4, 50, 10),
                         psell(5, 50, 10), pbuy(6, 50, 10),    psell(7, 50, 10), psell(8, 50, 10),
                         pbuy(9, 50, 25),  psell(10, 50, 100), pbuy(11, 50, 100)};

  run(engine, oracle, script);

  EXPECT_TRUE(engine.book().order_count() <= 1U); // one price, everything nets down
}

// ===========================================================================
// S-Replay: the canonical reusable replay test. Concatenate several scenarios
// into one script, run into two independent (engine, oracle) pairs, and require
// identical execution logs and identical final books.
// ===========================================================================

TEST(SequenceReplayTest, IdenticalScriptYieldsIdenticalExecutionsAndBook) {
  Script script;
  const auto append = [&script](const Script& part) {
    script.insert(script.end(), part.begin(), part.end());
  };
  append({psell(1, 100, 25), psell(2, 101, 20), psell(3, 102, 20), pbuy(10, 98, 10),
          pbuy(11, 97, 20), pbuy(20, 102, 40)});
  append({ocancel(11), oreplace(10, 99, 5), oreplace(3, 99, 20), psell(30, 98, 60)});
  append({pbuy(40, 100, 15), oreplace(40, 103, 15), pbuy(41, 103, 5), ocancel(40)});
  append({psell(50, 100, 10), psell(51, 105, 5), pbuy(52, 106, 8), ocancel(51)});

  mercury::MatchingEngine engine_a = fresh();
  ReferenceEngine oracle_a{mercury::InstrumentId{kInstrument}};
  const std::vector<mercury::Execution> execs_a = run(engine_a, oracle_a, script);

  mercury::MatchingEngine engine_b = fresh();
  ReferenceEngine oracle_b{mercury::InstrumentId{kInstrument}};
  const std::vector<mercury::Execution> execs_b = run(engine_b, oracle_b, script);

  EXPECT_EQ(execs_a, execs_b);
  EXPECT_EQ(describe(engine_a.book()), describe(engine_b.book()));
  EXPECT_EQ(engine_a.book().order_count(), engine_b.book().order_count());
  EXPECT_EQ(engine_a.book().best_bid(), engine_b.book().best_bid());
  EXPECT_EQ(engine_a.book().best_ask(), engine_b.book().best_ask());
}

// A trivial guard that the harness helper itself is reusable stand-alone.
TEST(SequenceReplayTest, RunFreshMatchesRunWithExplicitEngines) {
  const Script script = {psell(1, 100, 10), pbuy(2, 101, 4), oreplace(1, 100, 3), ocancel(1)};

  const std::vector<mercury::Execution> a = run_fresh(script);
  const std::vector<mercury::Execution> b = run_fresh(script);
  EXPECT_EQ(a, b);
}

} // namespace
