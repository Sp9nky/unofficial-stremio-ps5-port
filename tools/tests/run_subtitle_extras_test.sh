#!/usr/bin/env bash
# Offline test of the extras sent to subtitle addons: bash tools/tests/run_subtitle_extras_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/subtitle_extras_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/gl" -I"$root/third_party" \
    "$root/tools/tests/subtitle_extras_test.cpp" "$root/src/stremio.cpp" "$root/src/http.cpp" "$root/src/util.cpp" \
    -lcurl -lcrypto -lpthread -o "$out"
"$out"
