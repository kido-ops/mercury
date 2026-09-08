#ifndef MERCURY_GATEWAY_ASIO_HPP
#define MERCURY_GATEWAY_ASIO_HPP

// Single include point for Asio across the gateway transport layer.
//
// Standalone Asio (ASIO_STANDALONE is set by the mercury::asio target). The
// include directory is attached SYSTEM, so Mercury's own warning flags do not
// fire from inside Asio's templates and no local pragma dance is needed here.
//
// Phase 3B / later: to move to Boost.Asio, change the include below to
// <boost/asio.hpp> and the alias to `= ::boost::asio;`. No other gateway file
// names `asio::` directly - they all use `mercury::gateway::net`.

#include <asio.hpp>

namespace mercury::gateway {
namespace net = ::asio;
} // namespace mercury::gateway

#endif // MERCURY_GATEWAY_ASIO_HPP
