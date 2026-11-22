#!/usr/bin/env bash
# Configure and build spotic into tmp/build-<profile>.
#
# On Windows (Git Bash / MSYS2) the MSVC environment loaded from .env uses
# POSIX-style paths (/d/...); cl.exe and link.exe require native paths, so
# INCLUDE/LIB are converted before invoking CMake.
#
# Usage: scripts/build.sh [debug|release]

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

PROFILE="${1:-debug}"
case "${PROFILE}" in
    debug)
        BUILD_DIR="tmp/build-debug"
        CMAKE_BUILD_TYPE="Debug"
        SANITIZERS="ON"
        ;;
    release)
        BUILD_DIR="tmp/build-release"
        CMAKE_BUILD_TYPE="Release"
        SANITIZERS="OFF"
        ;;
    *)
        echo "usage: $0 [debug|release]" >&2
        exit 1
        ;;
esac

# Load local toolchain configuration (.env) when present. It is git-ignored and
# may define PATH/INCLUDE/LIB for the standalone MSVC toolset.
if [ -f "${ROOT}/.env" ]; then
    set -a
    # shellcheck disable=SC1091
    source "${ROOT}/.env"
    set +a
fi

if command -v cygpath >/dev/null 2>&1; then
    to_native() {
        echo "$1" | tr ';' '\n' | grep -v '^$' |
            while IFS= read -r entry; do cygpath -w "${entry}"; done | tr '\n' ';'
    }
    if [ -n "${INCLUDE:-}" ]; then
        INCLUDE="$(to_native "${INCLUDE}")"
        export INCLUDE
    fi
    if [ -n "${LIB:-}" ]; then
        LIB="$(to_native "${LIB}")"
        export LIB
    fi
fi

if [ -x "${ROOT}/.venv/Scripts/cmake.exe" ]; then
    CMAKE_BIN="${ROOT}/.venv/Scripts/cmake.exe"
elif [ -x "${ROOT}/.venv/bin/cmake" ]; then
    CMAKE_BIN="${ROOT}/.venv/bin/cmake"
elif command -v cmake >/dev/null 2>&1; then
    CMAKE_BIN="$(command -v cmake)"
else
    echo "error: cmake not found (install it, e.g. 'uv pip install cmake ninja')" >&2
    exit 1
fi

if [ -x "${ROOT}/.venv/Scripts/ninja.exe" ]; then
    export PATH="${ROOT}/.venv/Scripts:${PATH}"
fi

"${CMAKE_BIN}" -S . -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE}" \
    -DSPOTIC_ENABLE_SANITIZERS="${SANITIZERS}"
"${CMAKE_BIN}" --build "${BUILD_DIR}"

echo "built: ${BUILD_DIR}"
