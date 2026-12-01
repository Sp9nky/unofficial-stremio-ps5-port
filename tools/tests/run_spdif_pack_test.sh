#!/usr/bin/env bash
# Offline test of the passthrough packer (src/spdif_pack.cpp) and decisions (src/passthrough.c). Run where clang++,
# ffmpeg and FFmpeg's development files are (the build VM):
#   bash tools/tests/run_spdif_pack_test.sh
# Makes 10 s of 5.1 audio in each format with ffmpeg, packs it as the player does and compares the result with
# ffmpeg's own spdif muxer.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
tmp=${TMPDIR:-/tmp}/spdif_pack_test
mkdir -p "$tmp"

${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$root/src" "$root/tools/tests/passthrough_test.c" "$root/src/passthrough.c" \
  -o "$tmp/passthrough_test"
"$tmp/passthrough_test"

${CXX:-clang++-18} -std=c++20 -Wall -Wextra -I"$root/src" -I"$root/third_party" "$root/tools/tests/spdif_pack_test.cpp" "$root/src/spdif_pack.cpp" \
  -x c++ "$root/src/passthrough.c" $(pkg-config --cflags --libs libavformat libavcodec libavutil) -lpthread -o "$tmp/spdif_pack_test"

gen() {  # codec, file
  ffmpeg -hide_banner -loglevel error -y -f lavfi -i "sine=f=440:d=10:r=48000" -ac 6 -strict -2 -c:a "$1" "$tmp/$2.mka"
}
gen ac3 ac3
gen eac3 eac3
gen truehd truehd
gen dca dts
ref() {  # file, kind, extra muxer options...
  local file=$1 kind=$2
  shift 2
  ffmpeg -hide_banner -loglevel error -y -i "$tmp/$file.mka" -c copy -f spdif "$@" "$tmp/$kind.spdif" 2>/dev/null
}
ref ac3 ac3
ref eac3 eac3
ref truehd truehd
ref dts dts
ref dts dtshd -dtshd_rate 192000

failed=0
for k in ac3:ac3 eac3:eac3 truehd:truehd dts:dts dts:dtshd; do
  "$tmp/spdif_pack_test" "$tmp/${k%%:*}.mka" "${k##*:}" "$tmp/${k##*:}.spdif" 10 || failed=1
done
exit $failed
