#!/usr/bin/env bash
# Does a video play to its last picture and end, also when its sound is shorter? Run where clang++, libcurl, FFmpeg (with
# its program) and pkg-config are.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
port=${PORT:-18997}
out=${TMPDIR:-/tmp}/player_end_test
mkdir -p "$out"
make_video() { # <name> <arguments: the inputs for the sound, maps>
    local name=$1; shift
    ffmpeg -v error -y -f lavfi -i "testsrc2=s=320x180:r=24:d=4" "$@" -c:v mpeg4 -q:v 5 -c:a aac "$out/$name.mkv"
}
make_video equal -f lavfi -i "sine=d=4"
make_video short -f lavfi -i "sine=d=2"
make_video slightly -f lavfi -i "sine=d=3.9"
make_video long -f lavfi -i "sine=d=5"
make_video silent
make_video dual -f lavfi -i "sine=d=2.5" -f lavfi -i "sine=f=300:d=4" -map 0:v -map 1:a -map 2:a
${CXX:-clang++-18} -std=c++20 -O1 -g ${SANITIZE:-} -I"$root/src" -I"$root/third_party" "$root/tools/tests/player_end_test.cpp" \
    "$root"/src/{player,netstream,http,util,tasks,pcm_out,hwdec_ps5,yuv_convert,subtitles,stremio,bidi}.cpp "$root"/src/torrent/*.cpp "$root"/src/usenet/*.cpp \
    $(pkg-config --cflags --libs libavformat libavcodec libavutil libswresample libswscale) ${LIB_FLAGS:-} -lcurl -lcrypto -lpthread -o "$out/test"
python3 "$root/tools/tests/serve_ranges.py" "$port" "$out" &
server=$!
trap 'kill $server 2>/dev/null || true' EXIT
for _ in $(seq 1 50); do (echo > /dev/tcp/127.0.0.1/$port) 2>/dev/null && break; sleep 0.1; done
# All at once: they mostly wait.
pids=()
while read -r what name length whole; do
    "$out/test" "$what" "http://127.0.0.1:$port/$name.mkv" "$length" "${whole:-$length}" > "$out/$what-$name.log" 2>&1 &
    pids+=("$!:$what-$name")
done <<'LIST'
play equal 4
play short 4
play slightly 4
play long 4 5
play silent 4
play dual 4
pause short 4
seek short 4
LIST
failed=0
for p in "${pids[@]}"; do
    wait "${p%%:*}" || failed=1
    echo "${p#*:}: $(grep -aE '^(ok|FAILED)' "$out/${p#*:}.log" || echo 'FAILED: it crashed')"
done
[ $failed = 0 ] && echo "player end: all checks passed" || { echo "player end: FAILED"; exit 1; }
