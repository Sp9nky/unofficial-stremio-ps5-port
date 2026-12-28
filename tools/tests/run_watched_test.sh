#!/usr/bin/env bash
# The account's record of watched episodes, for a series that has none yet.
#   bash tools/tests/run_watched_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/watched_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/gl" -I"$root/ui" -I"$root/third_party" "$root/tools/tests/watched_test.cpp" "$root/gl/watched.cpp" "$root/src/util.cpp" ${LIB_FLAGS:--lz -lcrypto} -o "$out"
"$out"
