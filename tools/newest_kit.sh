#!/usr/bin/env bash
# The update helper only starts on a firmware that the start code of the PS5 payload SDK knows (gl/build.sh), and that list
# grows whenever a newer firmware is opened. Is the commit in build.sh the newest one that changed that code?
#
#   tools/newest_kit.sh            fails when it is not: no release is built with an old one (.github/workflows/release-build.yml)
#   tools/newest_kit.sh --update   writes the newest one into build.sh; then build and test
set -euo pipefail
build=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/build.sh
url=https://github.com/ps5-payload-dev/sdk.git
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
git clone -q --bare --single-branch --filter=blob:none "$url" "$tmp/sdk"
newest=$(git -C "$tmp/sdk" log -1 --format=%H -- crt)
last=$(git -C "$tmp/sdk" show "$newest:crt/kernel.c" | sed -n 's/.*case 0x\([0-9a-f]*\)\([0-9a-f]\{2\}\)0000:.*/\1.\2/p' | sort -t. -k1,1n -k2,2n | tail -1)
pinned=$(sed -n 's#.*ps5-payload-dev/sdk\.git \([0-9a-f]\{40\}\)$#\1#p' "$build")
[ ${#newest} = 40 ] && [ ${#pinned} = 40 ] && [ -n "$last" ] || { echo "newest_kit: could not read the SDK or build.sh" >&2; exit 2; }
if [ "$newest" = "$pinned" ]; then
    echo "the update helper's kit is the newest: firmware up to $last"
elif [ "${1:-}" = --update ]; then
    perl -pi -e "s/$pinned/$newest/; s/^(# This one knows everything up to ).*/\${1}$last./" "$build"
    echo "the update helper's kit is updated: firmware up to $last. Build and test it, then commit build.sh."
else
    echo "The PS5 SDK has newer start code (firmware up to $last). Run tools/newest_kit.sh --update, build and test." >&2
    exit 1
fi
