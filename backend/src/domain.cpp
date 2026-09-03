// The Phase 1A domain primitives (mercury/types.hpp, mercury/order.hpp) are
// header-only: they are small constexpr value types with no out-of-line
// definitions. This translation unit exists so that a plain `mercury_core`
// library build still compiles the headers and evaluates their static_assert
// contracts, independently of whether any test happens to include them.

#include "mercury/order.hpp"
#include "mercury/types.hpp"
