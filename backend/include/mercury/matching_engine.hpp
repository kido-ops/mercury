#ifndef MERCURY_MATCHING_ENGINE_HPP
#define MERCURY_MATCHING_ENGINE_HPP

#include <vector>

#include "mercury/execution.hpp"
#include "mercury/order.hpp"
#include "mercury/order_book.hpp"
#include "mercury/types.hpp"

namespace mercury {

/// Price-time-priority limit-order matching for a single instrument.
///
///     MatchingEngine  ->  OrderBook
///
/// The engine owns its OrderBook and is the only thing that mutates it. Callers
/// submit incoming orders to process(); the OrderBook keeps the resting side,
/// the engine keeps the matching policy.
///
/// Execution price
/// ---------------
/// Every trade executes at the RESTING (maker) order's price, never the
/// incoming (taker) order's price. An incoming BUY @ 105 that lifts a resting
/// ASK @ 100 trades at 100; the taker's limit only gates whether a trade may
/// happen at all.
///
/// Matching order
/// --------------
/// While the incoming order still has quantity and the best opposite price
/// crosses its limit, the engine trades against that price, oldest resting
/// order first, advancing to the next price only once the current one is
/// exhausted. It stops at the first opposite price that does not cross.
/// Equality crosses: BUY @ 100 matches ASK @ 100.
///
/// Remainder
/// ---------
/// Any quantity left after matching rests on the incoming order's side at the
/// incoming order's original limit price, keeping its OrderId. An order that
/// fully executes never rests and its OrderId is never added to the book.
///
/// After a successful process(), the managed book holds no matchable crossed
/// liquidity: when both sides are non-empty, best_bid < best_ask.
///
/// Exception safety (see docs/decisions/0004-matching-engine.md):
///   * Wrong instrument and duplicate active OrderId are rejected up front,
///     before any matching or mutation; the engine is left unchanged.
///   * Once matching has begun, a std::bad_alloc (accumulating the result
///     vector, or resting the remainder) can leave the book with some fills
///     already applied and the remainder un-rested. Phase 1C does not roll
///     this back and does not claim a whole-operation strong guarantee.
class MatchingEngine {
public:
  explicit MatchingEngine(InstrumentId instrument) noexcept : book_{instrument} {}

  [[nodiscard]] InstrumentId instrument() const noexcept { return book_.instrument(); }

  /// Read-only view of the resting book, for inspection and tests. Resting
  /// liquidity is produced only by feeding orders through process().
  [[nodiscard]] const OrderBook& book() const noexcept { return book_; }

  /// Match an incoming limit order against resting liquidity, then rest any
  /// unfilled remainder. Returns the executions produced, in the order they
  /// occurred (empty when nothing crossed).
  ///
  /// Throws std::invalid_argument - before any matching or mutation - if the
  /// order is for another instrument or its OrderId is already active in the
  /// book. The engine is unchanged in that case.
  std::vector<Execution> process(const Order& incoming);

private:
  OrderBook book_;
};

} // namespace mercury

#endif // MERCURY_MATCHING_ENGINE_HPP
