#include "support/book_testing.hpp"

#include <ostream>

#include "mercury/execution.hpp"
#include "mercury/types.hpp"

namespace mercury {

// Readable failure output for Execution (GoogleTest finds this by ADL). Defined
// out of line so every engine-level test TU can share one definition.
void PrintTo(const Execution& execution, std::ostream* os) {
  *os << "Exec{maker=" << execution.maker().value() << " taker=" << execution.taker().value() << " "
      << (execution.aggressor() == Side::Buy ? "BUY" : "SELL") << " "
      << execution.quantity().value() << " @ " << execution.price().ticks() << "}";
}

} // namespace mercury
