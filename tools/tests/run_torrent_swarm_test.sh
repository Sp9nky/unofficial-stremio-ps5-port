#!/usr/bin/env bash
# How soon the torrent engine finds people and gets what the player waits for, against a pretend swarm (mock_swarm.py): nothing
# leaves this machine but a few packets to addresses that do not exist. Needs libcurl, OpenSSL's libcrypto and python3.
#   bash tools/tests/run_torrent_swarm_test.sh [group ...]     SANITIZE=address,undefined (or thread) builds it with those checks
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
tmp=$(mktemp -d)
trap 'pkill -P $$ 2>/dev/null || true; [ -n "${KEEP:-}" ] || rm -rf "$tmp"' EXIT
trap 'exit 1' INT TERM
[ -z "${KEEP:-}" ] || echo "kept: $tmp"
ulimit -n 2048 2>/dev/null || true
mkdir "$tmp/miniupnpc" && touch "$tmp"/miniupnpc/{miniupnpc,upnpcommands,upnperrors}.h  # the test has its own
checks=(${SANITIZE:+-fsanitize=$SANITIZE})
dht=${DHT_SOURCE:-$root/src/torrent/dht.c}
${CXX:-clang++-18} -x c -O1 -g -w ${checks[@]+"${checks[@]}"} -c "$dht" -o "$tmp/dht.o"
${CXX:-clang++-18} -std=c++20 -O1 -g -Wall -Wextra ${checks[@]+"${checks[@]}"} -DHAVE_DHT -DHAVE_UPNP -I"$tmp" -I"$root/src" -isystem "$root/third_party" \
  "$root/tools/tests/torrent_swarm_test.cpp" "$tmp/dht.o" "$root"/src/{torrent/bencode,util,http}.cpp ${LIB_FLAGS:--lcurl -lcrypto} -lpthread -o "$tmp/test"
python3 "$root/tools/tests/mock_swarm.py" "$tmp" & mock=$!
for _ in $(seq 1 300); do [ -f "$tmp/env" ] && break; kill -0 $mock 2>/dev/null || { echo "skipped: this machine has no network address"; exit 0; }; sleep 0.1; done
# Each group is a program of its own. The one with numbers that depend on the machine's speed goes last, alone.
bad=0
one() { "$tmp/test" "$tmp" "$1" > "$tmp/log-$1" 2>&1; }
pids=(); groups=(${*:-trackers router change tries dht list parts order swarm}); side=(); last=()
for g in "${groups[@]}"; do if [ "$g" = swarm ]; then last=(swarm); else side+=("$g"); one "$g" & pids+=($!); fi; done
for p in ${pids[@]+"${pids[@]}"}; do wait "$p" || bad=1; done
for g in ${last[@]+"${last[@]}"}; do one "$g" || bad=1; done
for g in ${side[@]+"${side[@]}"} ${last[@]+"${last[@]}"}; do echo "== $g"; if [ -n "${VERBOSE:-}" ] || ! grep -q "^ok" "$tmp/log-$g"; then cat "$tmp/log-$g"; else grep -E "^(ok|FAIL|skip) |ERROR|runtime error|WARNING: Thread" "$tmp/log-$g" || true; fi; done
[ $bad = 0 ] && echo "torrent swarm: all checks passed" || echo "torrent swarm: something failed"
exit $bad
