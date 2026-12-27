#!/usr/bin/env bash
# Offline test of the player's settings bar (ui/player_menu.hpp):
#   bash tools/tests/run_player_menu_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/player_menu_test_bin
${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/ui" -I"$root/third_party/hui/src" "$root/tools/tests/player_menu_test.cpp" -o "$out"
"$out"
