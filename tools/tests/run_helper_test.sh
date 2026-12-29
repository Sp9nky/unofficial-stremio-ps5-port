#!/usr/bin/env bash
# Offline test of starting the update helper: a payload loader that works, fails, talks or says nothing.
#   bash tools/tests/run_helper_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/helper_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/third_party" "$root/tools/tests/helper_test.cpp" "$root/src/util.cpp" ${LIB_FLAGS:--lcrypto} -o "$out"
"$out"
