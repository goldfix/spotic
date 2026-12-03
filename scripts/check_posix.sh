#!/usr/bin/env bash
# Compile-only check of the POSIX branches (Linux and macOS) with the strict flags of
# AGENTS.md section 5, from any host, using zig's bundled clang and libc headers.
#
# Nothing is linked or executed: it only proves that the code that is not compiled on a
# Windows host (fork/exec, termios, procfs, prctl, libproc, ...) builds without warnings.
# Runtime behaviour and ASan/UBSan still need a real Linux/macOS run (see MEMORY.md).
#
# Requires `uv` (downloads the `ziglang` wheel on first use). Usage: scripts/check_posix.sh

set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"
mkdir -p tmp

FLAGS="-std=c11 -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wformat=2 \
-Wformat-security -Wnull-dereference -Wdouble-promotion -Wundef -Wstrict-prototypes \
-Wmissing-prototypes -Isrc -Isource_app/cJSON -Isource_app/curl/include"
TARGETS="x86_64-linux-gnu aarch64-linux-gnu arm-linux-gnueabihf aarch64-macos x86_64-macos"
status=0

for target in ${TARGETS}; do
    echo "=== ${target}"
    for source in src/*.c tests/test_c_units.c tests/mock_soloist_launcher.c; do
        # shellcheck disable=SC2086
        if ! output=$(uvx --from ziglang python -m ziglang cc -target "${target}" ${FLAGS} \
                -c -o tmp/check_posix.o "${source}" 2>&1); then
            echo "--- ${source}"
            echo "${output}" | grep -v 'warning(zcu)' | head -30
            status=1
        fi
    done
done
rm -f tmp/check_posix.o
[ "${status}" -eq 0 ] && echo "POSIX compile check: OK"
exit "${status}"
