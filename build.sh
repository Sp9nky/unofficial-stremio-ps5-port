#!/usr/bin/env bash
# Builds Stremio for PS5 and packages it. Run inside WSL/Ubuntu:
#
#   ./build.sh            install the toolchain if needed, build, package
#
# Output (dist/):
#   PPSA77711.ffpfsc      the whole app as one image file: copy it to
#                         /data/homebrew/ (ShadowMountPlus mounts it). File
#                         permissions are inside it, so they survive any copy
#   PPSA77711/            the same as a folder, for /data/homebrew/PPSA77711
#                         (needs its execute permission restored after copying
#                         with tools that drop it, like PS5 Upload)
#   PPSA77711.zip         the folder, zipped
#
# Stremio is the title's own eboot.bin: one native app, no launcher, no ELF
# loader. See gl/build.sh for how it is compiled and linked.

set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SDK="${PS5_PAYLOAD_SDK:-/opt/ps5-payload-sdk}"

need_apt() {
    local missing=()
    for p in "$@"; do dpkg -s "$p" >/dev/null 2>&1 || missing+=("$p"); done
    if [ ${#missing[@]} -gt 0 ]; then
        echo ">> installing ${missing[*]}"
        sudo apt-get update
        sudo apt-get install -y "${missing[@]}"
    fi
}

# ---------------------------------------------------------------------------
# Toolchain: the PS5 payload SDK with prebuilt FFmpeg, curl, libwebp, ...
need_apt clang-18 lld-18 llvm-18 cmake make pkg-config python3 wget zip git ninja-build ccache python3-venv unzip curl

if ! [ -e "$SDK/target/user/homebrew/lib/libavformat.a" ]; then
    echo ">> downloading the PS5 payload SDK + libraries (about 330 MB)"
    wget -q --show-progress -O /tmp/ps5-payload-dev.tar.gz \
        https://github.com/ps5-payload-dev/pacbrew-repo/releases/download/v0.41.1/ps5-payload-dev.tar.gz
    echo "e811bc2e4676c5bb7f80a8fe928d2985dce599996a5ca6b54da3e72699287887  /tmp/ps5-payload-dev.tar.gz" | sha256sum --check --quiet
    sudo tar xf /tmp/ps5-payload-dev.tar.gz -C /
    rm -f /tmp/ps5-payload-dev.tar.gz
fi
export PS5_PAYLOAD_SDK="$SDK"

# github.com/blackbearreloaded, where the three downloads below came from, is gone.
# These are copies of the same versions; the commit hash or SHA-256 fixes the content.
fetch_pinned() { # <dir> <url> <full commit hash>
    [ -d "$1/.git" ] || git init -q "$1"
    git -C "$1" cat-file -e "$3^{commit}" 2>/dev/null || git -C "$1" fetch -q "$2" "$3"
    git -C "$1" checkout -q "$3"
}

# The native app's PS5 tooling (converter, signer, libc.prx loader shim) comes
# from ps5-native-app-boilerplate.
BP="${BOILERPLATE_DIR:-$HOME/ps5-native-app-boilerplate}"
fetch_pinned "$BP" https://github.com/drakmor/ps5-native-app-boilerplate.git f98de734b68b0b980d38ff03a330066afd6ae16d
# Its zlib comes from zlib.net, which often answers GitHub's machines with something else. The same file from zlib's own
# GitHub page, put where the script looks; it checks the SHA-256 again.
ZLIB_ARCHIVE="$BP/.deps/native/zlib/zlib-1.3.2.tar.gz"
if ! [ -e "$ZLIB_ARCHIVE" ]; then
    mkdir -p "$(dirname "$ZLIB_ARCHIVE")"
    wget -q -O "$ZLIB_ARCHIVE.part" https://github.com/madler/zlib/releases/download/v1.3.2/zlib-1.3.2.tar.gz
    echo "bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16  $ZLIB_ARCHIVE.part" | sha256sum --check --quiet
    mv "$ZLIB_ARCHIVE.part" "$ZLIB_ARCHIVE"
fi
make -C "$BP" deps >/dev/null
[ -f "$BP/runtime/libc.prx" ] || (cd "$BP" && bash tools/rebuild-libc.sh >/dev/null)
(cd "$BP" && bash tools/build-host-tools.sh >/dev/null)

# The OpenGL SDK (ps5-opengl, a pinned release checked against its SHA-256) is
# downloaded by ps5-homebrew-ui's own script. The toolkit's sources are in
# third_party/hui; the clone is only for that script.
KIT="${KIT_DIR:-$HOME/ps5-homebrew-ui}"
fetch_pinned "$KIT" https://github.com/BlackBearRevived/ps5-homebrew-ui.git 4bd942579dd981b3df9c740438489ca6a614ddc0

# Put the OpenGL SDK where the toolkit's script looks, so it does not need its own URL.
GL_ARCHIVE="$KIT/.deps/ps5-opengl/ps5-opengl-sdk-1.0.0.tar.gz"
if ! [ -e "${GL_ARCHIVE%.tar.gz}/sdk/manifest.sha256" ] && ! [ -e "$GL_ARCHIVE" ]; then
    mkdir -p "$(dirname "$GL_ARCHIVE")"
    wget -q --show-progress -O "$GL_ARCHIVE.part" \
        https://github.com/JVK3R/ps5-opengl/releases/download/v1.0.0/ps5-opengl-sdk-1.0.0.tar.gz
    echo "f93643c04c843d56143b00951df1f8042ea7706ae9f19e4e9abf158e1ead77c5  $GL_ARCHIVE.part" | sha256sum --check --quiet
    mv "$GL_ARCHIVE.part" "$GL_ARCHIVE"
fi

# The start code of the update helper (gl/build.sh): the firmwares it knows. tools/newest_kit.sh keeps this the newest.
# This one knows everything up to 14.42.
SDK_SRC="${SDK_SRC:-$HOME/ps5-payload-sdk-src}"
fetch_pinned "$SDK_SRC" https://github.com/ps5-payload-dev/sdk.git dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0

# ---------------------------------------------------------------------------
BOILERPLATE_DIR="$BP" KIT_DIR="$KIT" SDK_SRC="$SDK_SRC" bash "$HERE/gl/build.sh" PPSA77711 "Stremio"
echo
echo "Done: copy dist/PPSA77711.ffpfsc to /data/homebrew/"
echo "      (or the folder dist/PPSA77711 to /data/homebrew/PPSA77711)"
ls -la "$HERE/dist" "$HERE/dist/PPSA77711/sce_sys"
