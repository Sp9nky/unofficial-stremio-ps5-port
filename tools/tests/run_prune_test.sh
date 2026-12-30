#!/usr/bin/env bash
# Offline test of cleaning a cache folder (src/util.cpp):
#   bash tools/tests/run_prune_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/prune_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/third_party" "$root/tools/tests/prune_test.cpp" "$root/src/util.cpp" ${LIB_FLAGS:--lcrypto} -o "$out"
"$out" "$out.log"
