# ---------------------------------------------------------------------------
# Standalone Asio (header-only), pinned via FetchContent - the same mechanism,
# and the same reproducibility rationale, as GoogleTest and Google Benchmark
# (ADR 0001). This is deliberately NOT Boost.Asio: Phase 3A needs exactly one
# header-only networking library, and the project's dependency policy is
# minimal, pinned, in-tree, no package manager. The programming model is
# identical to Boost.Asio; a later move to Boost.Asio (e.g. if Boost.Beast is
# needed) is a change to this file plus mercury/gateway/asio.hpp's namespace
# alias. See docs/decisions/0010-tcp-order-entry-gateway.md.
# ---------------------------------------------------------------------------
include(FetchContent)

FetchContent_Declare(
  asio
  GIT_REPOSITORY https://github.com/chriskohlhoff/asio.git
  GIT_TAG asio-1-38-2
  GIT_SHALLOW TRUE)

FetchContent_MakeAvailable(asio)

# An INTERFACE carrier, attached only to Mercury's networking targets. Never
# reaches mercury_core, mercury_order_entry, the core tests, or the benchmarks.
add_library(mercury_asio INTERFACE)
add_library(mercury::asio ALIAS mercury_asio)

# SYSTEM: keep Mercury's -Wconversion / -Wshadow / -Wpedantic from firing inside
# Asio's own templates. clang-tidy also skips system headers by default.
target_include_directories(mercury_asio SYSTEM INTERFACE
                           ${asio_SOURCE_DIR}/asio/include)
target_compile_definitions(mercury_asio INTERFACE ASIO_STANDALONE
                                                  ASIO_NO_DEPRECATED)

find_package(Threads REQUIRED)
target_link_libraries(mercury_asio INTERFACE Threads::Threads)
