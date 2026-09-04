#ifndef MERCURY_TESTS_SUPPORT_SEQUENCE_HARNESS_HPP
#define MERCURY_TESTS_SUPPORT_SEQUENCE_HARNESS_HPP

// A small operation-script harness shared by the scripted and generated suites.
// `apply_op` runs one operation through the real engine and the oracle in
// lockstep and checks everything that must agree; `run` loops it over a script.

#include <cstdint>
#include <optional>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"
#include "support/book_testing.hpp"
#include "support/reference_engine.hpp"

#include <gtest/gtest.h>

namespace mercury::test_support {

struct Op {
  enum class Kind : std::uint8_t { ProcessBuy, ProcessSell, Cancel, Replace };
  Kind kind;
  std::uint64_t id;
  std::int64_t price; // ProcessBuy / ProcessSell / Replace
  std::int64_t qty;   // ProcessBuy / ProcessSell / Replace
};

inline Op pbuy(std::uint64_t id, std::int64_t price, std::int64_t qty) {
  return Op{.kind = Op::Kind::ProcessBuy, .id = id, .price = price, .qty = qty};
}
inline Op psell(std::uint64_t id, std::int64_t price, std::int64_t qty) {
  return Op{.kind = Op::Kind::ProcessSell, .id = id, .price = price, .qty = qty};
}
inline Op ocancel(std::uint64_t id) {
  return Op{.kind = Op::Kind::Cancel, .id = id, .price = 0, .qty = 0};
}
inline Op oreplace(std::uint64_t id, std::int64_t price, std::int64_t qty) {
  return Op{.kind = Op::Kind::Replace, .id = id, .price = price, .qty = qty};
}

using Script = std::vector<Op>;

// Applies one op to both engines. After it: executions agree; ExpectBookInvariants;
// engine and oracle agree structurally; and when the op ran matching,
// ExpectExecutionInvariants + ExpectMakerTransitions against `before`. Returns
// the engine's executions for that op.
inline std::vector<Execution> apply_op(MatchingEngine& engine, ReferenceEngine& oracle,
                                       const Op& op) {
  const BookSnapshot before = snapshot_book(engine.book());

  std::vector<Execution> engine_execs;
  std::vector<Execution> oracle_execs;
  std::optional<Order> matched_incoming;

  switch (op.kind) {
  case Op::Kind::ProcessBuy:
  case Op::Kind::ProcessSell: {
    const Side side = op.kind == Op::Kind::ProcessBuy ? Side::Buy : Side::Sell;
    const Order incoming = make(op.id, side, op.price, op.qty);
    engine_execs = engine.process(incoming);
    oracle_execs = oracle.process(incoming);
    matched_incoming = incoming;
    break;
  }
  case Op::Kind::Cancel: {
    const bool engine_removed = engine.cancel(OrderId{op.id});
    const bool oracle_removed = oracle.cancel(OrderId{op.id});
    EXPECT_EQ(engine_removed, oracle_removed) << "cancel(" << op.id << ") disagreement";
    break;
  }
  case Op::Kind::Replace: {
    const RestingView* pre = before.find(OrderId{op.id});
    const std::optional<std::vector<Execution>> engine_result =
        engine.replace(OrderId{op.id}, Price{op.price}, Quantity{op.qty});
    const std::optional<std::vector<Execution>> oracle_result =
        oracle.replace(OrderId{op.id}, Price{op.price}, Quantity{op.qty});
    EXPECT_EQ(engine_result.has_value(), oracle_result.has_value())
        << "replace(" << op.id << ") applicability disagreement";
    if (engine_result.has_value() && oracle_result.has_value()) {
      engine_execs = *engine_result;
      oracle_execs = *oracle_result;
      if (pre != nullptr) {
        const bool price_changed = pre->price != Price{op.price};
        const bool grew = op.qty > pre->quantity.value();
        if (price_changed || grew) {
          matched_incoming = Order{OrderId{op.id}, engine.instrument(), pre->side, Price{op.price},
                                   Quantity{op.qty}};
        }
      }
    }
    break;
  }
  }

  EXPECT_EQ(engine_execs, oracle_execs) << "execution-log disagreement";
  ExpectBookInvariants(engine.book());
  expect_engines_agree(engine, oracle);

  if (matched_incoming.has_value()) {
    ExpectExecutionInvariants(engine_execs, *matched_incoming, engine.book());
    ExpectMakerTransitions(before, engine_execs, engine.book());
  }
  return engine_execs;
}

inline std::vector<Execution> run(MatchingEngine& engine, ReferenceEngine& oracle,
                                  const Script& script) {
  std::vector<Execution> all;
  for (const Op& op : script) {
    const std::vector<Execution> execs = apply_op(engine, oracle, op);
    all.insert(all.end(), execs.begin(), execs.end());
  }
  return all;
}

inline std::vector<Execution> run_fresh(const Script& script) {
  MatchingEngine engine{InstrumentId{kInstrument}};
  ReferenceEngine oracle{InstrumentId{kInstrument}};
  return run(engine, oracle, script);
}

} // namespace mercury::test_support

#endif // MERCURY_TESTS_SUPPORT_SEQUENCE_HARNESS_HPP
