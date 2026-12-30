#!/usr/bin/env bash
# Offline test of the in-app update: src/update_pick.h, updater/install.h and updater/in_place.h.
# Needs a C++ compiler and minizip (Ubuntu: libminizip-dev):
#   bash tools/tests/run_update_test.sh
# MINIZIP_FLAGS replaces pkg-config's flags.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/update_test_bin
${CXX:-c++} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/third_party" "$root/tools/tests/update_test.cpp" \
  ${MINIZIP_FLAGS:-$(pkg-config --cflags --libs minizip)} -o "$out"
"$out"
