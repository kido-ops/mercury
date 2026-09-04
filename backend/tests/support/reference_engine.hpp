#ifndef MERCURY_TESTS_SUPPORT_REFERENCE_ENGINE_HPP
#define MERCURY_TESTS_SUPPORT_REFERENCE_ENGINE_HPP

// A deliberately naive, test-only re-implementation of the matching engine's
// documented semantics (docs/decisions/0004-matching-engine.md +
// 0005-cancel-replace.md) over flat std::vector sides with linear scans - the
// opposite data-structure choices to production. Used as a differential oracle:
// the same operation stream is applied to MatchingEngine and to ReferenceEngine
// and the results are compared. See docs/decisions/0006-invariant-testing.md.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "mercury/execution.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"
#include "support/book_testing.hpp"

#include <gtest/gtest.h>

namespace mercury::test_support {

class ReferenceEngine {
public:
  explicit ReferenceEngine(InstrumentId instrument) noexcept : instrument_{instrument} {}

  [[nodiscard]] InstrumentId instrument() const noexcept { return instrument_; }

  std::vector<Execution> process(const Order& incoming);
  bool cancel(OrderId id) noexcept;
  std::optional<std::vector<Execution>> replace(OrderId id, Price new_price, Quantity new_quantity);

  [[nodiscard]] bool contains(OrderId id) const noexcept;
  [[nodiscard]] std::size_t order_count() const noexcept { return bids_.size() + asks_.size(); }
  [[nodiscard]] std::size_t bid_order_count() const noexcept { return bids_.size(); }
  [[nodiscard]] std::size_t ask_order_count() const noexcept { return asks_.size(); }
  [[nodiscard]] std::size_t bid_level_count() const noexcept { return level_count(bids_); }
  [[nodiscard]] std::size_t ask_level_count() const noexcept { return level_count(asks_); }
  [[nodiscard]] std::optional<Price> best_bid() const noexcept;
  [[nodiscard]] std::optional<Price> best_ask() const noexcept;
  [[nodiscard]] std::string describe() const;

private:
  struct Resting {
    OrderId id;
    Price price;
    Quantity quantity;
    std::uint64_t seq; // monotone arrival counter => FIFO within a price
  };

  std::vector<Execution> match_and_rest(const Order& incoming);
  void rest(const Order& order);

  static std::size_t level_count(const std::vector<Resting>& side) noexcept;

  InstrumentId instrument_;
  std::vector<Resting> bids_; // kept sorted: price desc, then seq asc
  std::vector<Resting> asks_; // kept sorted: price asc,  then seq asc
  std::uint64_t next_seq_ = 0;
};

// Structural agreement between the real engine and the oracle. Per-operation
// execution vectors are compared element-wise by the caller.
inline void expect_engines_agree(const MatchingEngine& engine, const ReferenceEngine& reference) {
  EXPECT_EQ(describe(engine.book()), reference.describe());
  EXPECT_EQ(engine.book().order_count(), reference.order_count());
  EXPECT_EQ(engine.book().bid_order_count(), reference.bid_order_count());
  EXPECT_EQ(engine.book().ask_order_count(), reference.ask_order_count());
  EXPECT_EQ(engine.book().bid_level_count(), reference.bid_level_count());
  EXPECT_EQ(engine.book().ask_level_count(), reference.ask_level_count());
  EXPECT_EQ(engine.book().best_bid(), reference.best_bid());
  EXPECT_EQ(engine.book().best_ask(), reference.best_ask());
}

} // namespace mercury::test_support

#endif // MERCURY_TESTS_SUPPORT_REFERENCE_ENGINE_HPP
