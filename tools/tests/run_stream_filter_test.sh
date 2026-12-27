#!/usr/bin/env bash
# Offline test of the pickers over the streams (ui/stream_filter.hpp):
#   bash tools/tests/run_stream_filter_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/stream_filter_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/ui" "$root/tools/tests/stream_filter_test.cpp" -o "$out"
"$out"
