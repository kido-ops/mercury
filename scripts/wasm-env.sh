# Source this to put cmake/ninja and Emscripten on PATH for the wasm build.
export EMSDK_PYTHON="${EMSDK_PYTHON:-$(command -v python3.12 || uv python find 3.12 2>/dev/null)}"
export EMSDK_QUIET=1
source "${EMSDK:-$HOME/emsdk}/emsdk_env.sh"
