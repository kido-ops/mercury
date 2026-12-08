# ---------------------------------------------------------------------------
# Phase 5: WebAssembly build of the simulator (Emscripten / Embind).
#
# The exact same mercury_core + mercury_sim sources as the native build are
# compiled to wasm32; only this thin binding layer is browser-specific. The
# output (mercury.js + mercury.wasm) lands in web/ next to the UI.
#
#   source ~/emsdk/emsdk_env.sh
#   emcmake cmake -S . -B build-wasm -G Ninja -DCMAKE_BUILD_TYPE=Release \
#     -DMERCURY_BUILD_TESTS=OFF -DMERCURY_BUILD_BENCHMARKS=OFF -DMERCURY_BUILD_GATEWAY=OFF
#   cmake --build build-wasm
# ---------------------------------------------------------------------------
add_executable(mercury_wasm bindings.cpp)
target_link_libraries(mercury_wasm PRIVATE mercury::sim mercury::warnings)
target_compile_options(mercury_wasm PRIVATE -ffp-contract=off)
set_target_properties(
  mercury_wasm
  PROPERTIES OUTPUT_NAME mercury
             SUFFIX ".mjs"
             RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/web/engine)
target_link_options(
  mercury_wasm
  PRIVATE
  -lembind
  -sMODULARIZE=1
  -sEXPORT_ES6=1
  -sEXPORT_NAME=createMercury
  -sENVIRONMENT=web,node
  -sALLOW_MEMORY_GROWTH=1
  -sINITIAL_MEMORY=33554432
  -sFILESYSTEM=0)
