#!/usr/bin/env bash
# Offline test of the log: private web addresses do not get into it.
#   bash tools/tests/run_log_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/log_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/third_party" "$root/tools/tests/log_test.cpp" "$root/src/util.cpp" ${LIB_FLAGS:--lcrypto} -o "$out"
"$out" "$out.log"
