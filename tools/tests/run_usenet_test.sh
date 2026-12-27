#!/usr/bin/env bash
# Usenet streams, against a provider made up by mock_nntp_server.py (TLS, sign-in, a connection limit, dropped
# connections, missing and damaged articles). Run where clang++, libcurl, FFmpeg, openssl and python3 are.
# SANITIZE=address,undefined (or thread) builds it with those checks.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
port=${PORT:-18563}
tmp=$(mktemp -d)
trap 'pkill -P $$ 2>/dev/null || true; pkill -f "mock_nntp_server.py $tmp " 2>/dev/null || true; [ -n "${KEEP:-}" ] || rm -rf "$tmp"' EXIT
trap 'exit 1' INT TERM
[ -z "${KEEP:-}" ] || echo "kept: $tmp"
flags=(-std=c++20 -g -O1 -Wall -Wextra ${SANITIZE:+-fsanitize=$SANITIZE} -I"$root/src" -I"$root/gl" -isystem "$root/third_party" $(pkg-config --cflags libavformat))
jobs=()
for f in "$root/tools/tests/usenet_test.cpp" "$root"/src/usenet/*.cpp "$root"/src/{stremio,debrid,http,util,tasks}.cpp; do
  ${CXX:-clang++-18} "${flags[@]}" -c "$f" -o "$tmp/$(basename "$f").o" & jobs+=($!)
done
for j in "${jobs[@]}"; do wait "$j"; done
${CXX:-clang++-18} "${flags[@]}" "$tmp"/*.o $(pkg-config --libs libavformat libavcodec libavutil) -lcurl -lcrypto -lpthread -ldl -o "$tmp/test"
echo "built in $SECONDS s"
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=localhost -addext subjectAltName=DNS:localhost -keyout "$tmp/key.pem" -out "$tmp/cert.pem" 2>/dev/null
if command -v ffmpeg >/dev/null; then
  ffmpeg -loglevel error -f lavfi -i testsrc2=s=1280x720:r=24:d=20 -f lavfi -i sine=d=20 -c:v mpeg4 -b:v 5M -c:a aac "$tmp/video.mkv"
else
  { printf '\x1a\x45\xdf\xa3'; head -c 12000000 /dev/urandom; } > "$tmp/video.mkv"
fi
if command -v rar >/dev/null; then  # volumes by the real program too
  mkdir "$tmp/real" && (cd "$tmp" && printf hello > a.nfo && rar a -idq -m0 -v300k real/Film.2020.rar a.nfo video.mkv &&
    for k in p hp; do mkdir real-$k; rar a -idq -m0 -v300k "-${k}real pässword" real-$k/Film.2020.rar a.nfo video.mkv; done)
fi
echo "ready after $SECONDS s"
# Each group with a provider of its own, all at once.
one() { # group port
  python3 "$root/tools/tests/mock_nntp_server.py" "$tmp" "$2" $(($2 + 10)) "$tmp/cert.pem" "$tmp/key.pem" > "$tmp/ready-$1" & local mock=$!
  for _ in $(seq 1 600); do grep -q ready "$tmp/ready-$1" && break; kill -0 $mock 2>/dev/null || return 1; sleep 0.1; done
  local r=0; "$tmp/test" "$2" $(($2 + 10)) "$tmp/video.mkv" "$tmp/cert.pem" "$1" > "$tmp/log-$1" 2>&1 || r=$?
  kill $mock; return $r
}
pids=(); groups=(${*:-files archives refused connections})
for g in "${groups[@]}"; do one "$g" "$port" & pids+=($!); port=$((port + 20)); done
bad=0; for p in "${pids[@]}"; do wait "$p" || bad=1; done
for g in "${groups[@]}"; do echo "== $g"; cat "$tmp/log-$g" || true; done
exit $bad
