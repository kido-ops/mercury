#ifndef MERCURY_MATCHING_ENGINE_HPP
#define MERCURY_MATCHING_ENGINE_HPP

#include <optional>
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
/// Order management (Phase 1D)
/// ---------------------------
/// cancel(id) removes a resting order by OrderId. replace(id, price, quantity)
/// amends one: a same-price downsize keeps the order's FIFO position; a
/// same-price upsize, and any price change, lose it (the order goes to the back
/// of its price level, after re-matching for a price change). replace takes no
/// Side or InstrumentId - both are inherited from the existing order, so a
/// side or instrument change is simply not expressible; do cancel + process
/// instead. A price change is handled as "remove the old order, then run the
/// replacement through the normal matching path", so replace introduces no new
/// matching logic and never leaves the managed book crossed.
///
/// Exception safety (see docs/decisions/0004-matching-engine.md and
/// docs/decisions/0005-cancel-replace.md):
///   * Wrong instrument and duplicate active OrderId are rejected up front,
///     before any matching or mutation; the engine is left unchanged.
///   * Once matching has begun, a std::bad_alloc (accumulating the result
///     vector, or resting the remainder) can leave the book with some fills
///     already applied and the remainder un-rested. Phase 1C does not roll
///     this back and does not claim a whole-operation strong guarantee.
///   * cancel() and the replace() same-price fast path are noexcept / strong.
///     replace()'s general path removes the old order first, then inherits the
///     narrow matching guarantee above: on a mid-match std::bad_alloc the old
///     order is already gone and is not restored.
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

  /// Cancel the resting order with `id`. Returns true if an order was removed,
  /// false if `id` is not currently resting (already filled, already cancelled,
  /// or never seen) - a normal outcome, not an error. noexcept and atomic:
  /// either the order is removed or nothing changes. Cancelling never matches
  /// and produces no executions.
  [[nodiscard]] bool cancel(OrderId id) noexcept;

  /// Replace the resting order with `id` with one for `new_price` and
  /// `new_quantity` (its Side and InstrumentId are kept). Returns std::nullopt
  /// if `id` is not currently resting - nothing changes. Otherwise returns the
  /// executions the replacement caused (empty for a pure downsize, a no-op
  /// resize, or a re-rest that does not cross); the replacement keeps `id`.
  ///
  /// FIFO priority: a same-price decrease keeps the order's queue slot; a
  /// same-price increase, and any price change, move it to the back of its
  /// price level. A price change removes the old order and routes the
  /// replacement through the same matching path as process(), so the book is
  /// never left crossed. See the class comment for the failure guarantee.
  [[nodiscard]] std::optional<std::vector<Execution>> replace(OrderId id, Price new_price,
                                                              Quantity new_quantity);

private:
  /// Shared body of process(): cross `incoming` against resting liquidity, then
  /// rest any remainder. No instrument / duplicate-id validation - process()
  /// does that first, and replace()'s general path has already freed `id` and
  /// built a replacement for this instrument and side. Behaviour-identical to
  /// the loop that used to live inline in process().
  std::vector<Execution> match_and_rest(const Order& incoming);

  OrderBook book_;
};

} // namespace mercury

#endif // MERCURY_MATCHING_ENGINE_HPP
