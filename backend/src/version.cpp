#include "mercury/version.hpp"

#include <string_view>

namespace mercury {

std::string_view version() noexcept {
  // Keep this in sync with the project() VERSION in the root CMakeLists.txt.
  // The "-phase0" suffix marks that no runtime trading behaviour exists yet.
  return "0.0.0-phase0";
}

} // namespace mercury
