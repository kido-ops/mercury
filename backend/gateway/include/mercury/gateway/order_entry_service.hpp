#ifndef MERCURY_GATEWAY_ORDER_ENTRY_SERVICE_HPP
#define MERCURY_GATEWAY_ORDER_ENTRY_SERVICE_HPP

#include "mercury/gateway/command.hpp"
#include "mercury/gateway/response.hpp"
#include "mercury/matching_engine.hpp"
#include "mercury/types.hpp"

// Phase 3A application layer: the ONLY code that calls MatchingEngine. No Asio,
// no sockets - this is the layer the socket-free tests drive directly.
//
// It is the "order ingestion boundary" mercury/types.hpp anticipates: it
// constructs OrderId / Price / Quantity / Order from the raw command fields and
// converts
//
//   * their construction-time std::invalid_argument (zero id, non-positive
//     price / quantity), and
//   * MatchingEngine::process's documented std::invalid_argument rejections
//     (wrong instrument, duplicate resting id),
//
// into an ErrorResponse. It does NOT catch std::bad_alloc or any other
// exception: those are not ordinary client-input errors and must not be
// reported as one. They propagate to the caller (the Session), which treats
// them as fatal to that one connection.
//
// The engine is BORROWED, not owned. The caller must keep it alive for the
// lifetime of the service.

namespace mercury::gateway {

class OrderEntryService {
public:
  explicit OrderEntryService(MatchingEngine& engine) noexcept : engine_{engine} {}

  // Not [[nodiscard]] - it mirrors MatchingEngine::process, which is also the
  // "do the thing" call and not marked. Callers normally want the Response, but
  // discarding it (e.g. seeding state in a test) is legitimate.
  Response apply(const Command& command);

  [[nodiscard]] InstrumentId instrument() const noexcept { return engine_.instrument(); }

private:
  Response handle(const NewCommand& command);
  Response handle(const CancelCommand& command);
  Response handle(const ReplaceCommand& command);

  MatchingEngine& engine_;
};

} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_ORDER_ENTRY_SERVICE_HPP
