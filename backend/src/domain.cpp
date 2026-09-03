// The header-only value types (mercury/types.hpp, mercury/order.hpp,
// mercury/execution.hpp) are small constexpr types with no out-of-line
// definitions. This translation unit exists so that a plain `mercury_core`
// library build still compiles the headers and evaluates their static_assert
// contracts, independently of whether any test happens to include them.

#include "mercury/execution.hpp"
#include "mercury/order.hpp"
#include "mercury/types.hpp"
