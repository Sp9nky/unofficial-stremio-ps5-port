#!/usr/bin/env bash
# Offline test of skipping the intro and going on at the credits: where they are, and when it is offered.
#   bash tools/tests/run_skip_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/skip_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/third_party" "$root/tools/tests/skip_test.cpp" "$root/src/skip_times.cpp" "$root/src/util.cpp" ${LIB_FLAGS:--lcrypto} -o "$out"
"$out"
