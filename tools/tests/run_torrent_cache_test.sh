#!/usr/bin/env bash
# Offline test of the torrent engine's cache in memory. Needs OpenSSL's libcrypto and curl's headers:
#   bash tools/tests/run_torrent_cache_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out=${TMPDIR:-/tmp}/torrent_cache_test_bin
${CXX:-clang++-18} -std=c++20 -O1 -Wall -Wextra -I"$root/src" -I"$root/third_party" "$root/tools/tests/torrent_cache_test.cpp" \
  "$root/src/torrent/bencode.cpp" "$root/src/util.cpp" "$root/src/http.cpp" ${LIB_FLAGS:--lcurl -lcrypto} -lpthread -o "$out"
"$out"
