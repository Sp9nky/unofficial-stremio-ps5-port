#!/usr/bin/env bash
# Offline test of what the updater may replace (updater/update_target.h) and of the
# version comparison (src/version_compare.h). Needs only a C++ compiler:
#   bash tools/tests/run_update_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/update_test_bin
${CXX:-c++} -std=c++20 -Wall -Wextra -I"$root/src" "$root/tools/tests/update_test.cpp" -o "$out"
"$out"
