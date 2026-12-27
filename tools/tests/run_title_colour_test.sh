#!/usr/bin/env bash
# Offline test of the colours of a title (ui/title_colour.hpp):
#   bash tools/tests/run_title_colour_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/title_colour_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/ui" -I"$root/third_party/hui/src" "$root/tools/tests/title_colour_test.cpp" -o "$out"
"$out"
