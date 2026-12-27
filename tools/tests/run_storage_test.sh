#!/usr/bin/env bash
# "Free up storage" without a console (updater/storage.h). Needs minizip's headers, like run_update_test.sh:
#   bash tools/tests/run_storage_test.sh
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
tmp=$(mktemp -d)
${CXX:-c++} -std=c++20 -Wall -Wextra "$root/tools/tests/storage_test.cpp" ${MINIZIP_FLAGS:-$(pkg-config --cflags --libs minizip)} -o "$tmp/test"
port=${PORT:-18990}
for mode in works slow busy lost image stuck stuck2 reopened; do
  port=$((port + 1))
  python3 "$root/tools/tests/mock_shadowmount.py" "$port" "$tmp/$mode" "$mode" &
  mock=$!
  for _ in $(seq 1 50); do (echo > "/dev/tcp/127.0.0.1/$port") 2>/dev/null && break; sleep 0.1; done
  "$tmp/test" "$port" "$tmp/$mode" "$mode" || { kill $mock; exit 1; }
  kill $mock; wait $mock 2>/dev/null || true
done
echo "all passed"
