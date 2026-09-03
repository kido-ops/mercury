#ifndef MERCURY_VERSION_HPP
#define MERCURY_VERSION_HPP

#include <string_view>

namespace mercury {

/// Returns the Mercury project version as a semantic-version string.
///
/// Phase 0 note: this function is a build/link/test canary. It carries no
/// trading semantics and should not be treated as a stable public API yet.
[[nodiscard]] std::string_view version() noexcept;

} // namespace mercury

#endif // MERCURY_VERSION_HPP
