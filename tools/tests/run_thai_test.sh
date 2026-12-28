#!/usr/bin/env bash
# Offline test of where Thai marks are drawn: bash tools/tests/run_thai_test.sh [expected file]
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
hui=$root/third_party/hui/src
out=${TMPDIR:-/tmp}/thai_test_bin
# load_ui_fonts() in the same file wants a renderer; the test never calls it, so the linker leaves it out.
if [ "$(uname)" = Darwin ]; then strip=-Wl,-dead_strip; else strip=-Wl,--gc-sections; fi
${CXX:-clang++-18} -std=c++20 -O1 -ffunction-sections -I"$root/ui" -I"$root/src" -I"$root/gl" -I"$hui" -I"$root/third_party/hui/third_party/stb" ${SANITIZE:-} ${GL_FLAGS:-} \
    "$root"/tools/tests/thai_test.cpp "$root/ui/dynamic_font.cpp" "$hui/gfx/font.cpp" "$hui/core/save_file.cpp" $strip -o "$out"
"$out" "$root/app/fonts" "${1:-$root/tools/tests/thai_expected.txt}"
