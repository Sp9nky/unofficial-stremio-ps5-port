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
        https://github.com/ps5-payload-dev/pacbrew-repo/releases/latest/download/ps5-payload-dev.tar.gz
    sudo tar xf /tmp/ps5-payload-dev.tar.gz -C /
    rm -f /tmp/ps5-payload-dev.tar.gz
fi
export PS5_PAYLOAD_SDK="$SDK"

# The native app's PS5 tooling (converter, signer, libc.prx loader shim) comes
# from ps5-native-app-boilerplate.
BP="${BOILERPLATE_DIR:-$HOME/ps5-native-app-boilerplate}"
BP_COMMIT=f98de73
# github.com/blackbearreloaded is gone: the first of these that has the pinned commit is used.
BP_REPOS=(${BOILERPLATE_REPO:-} https://github.com/blackbearreloaded/ps5-native-app-boilerplate.git
    https://github.com/Phononenom/ps5-native-app-boilerplate.git https://github.com/leolobato/ps5-native-app-boilerplate.git)
KIT_REPOS=(${KIT_REPO:-} https://github.com/blackbearreloaded/ps5-homebrew-ui.git
    https://github.com/BlackBearRevived/ps5-homebrew-ui.git https://github.com/Phononenom/ps5-homebrew-ui.git)

# Clones the first repo (of the rest of the arguments) that has the commit into the directory.
clone_pinned() {
    local dir=$1 commit=$2
    shift 2
    [ -d "$dir/.git" ] && git -C "$dir" cat-file -e "$commit^{commit}" 2>/dev/null && return 0
    local url
    for url in "$@"; do
        rm -rf "$dir"
        if GIT_TERMINAL_PROMPT=0 git clone -q "$url" "$dir" 2>/dev/null && git -C "$dir" cat-file -e "$commit^{commit}" 2>/dev/null; then
            echo ">> $(basename "$dir") from $url"
            return 0
        fi
    done
    echo "none of these has commit $commit: $*" >&2
    return 1
}
clone_pinned "$BP" "$BP_COMMIT" "${BP_REPOS[@]}"
git -C "$BP" checkout -q "$BP_COMMIT"
make -C "$BP" deps >/dev/null
[ -f "$BP/runtime/libc.prx" ] || (cd "$BP" && bash tools/rebuild-libc.sh >/dev/null)
(cd "$BP" && bash tools/build-host-tools.sh >/dev/null)

# The OpenGL SDK (ps5-opengl, a pinned release checked against its SHA-256) is
# downloaded by ps5-homebrew-ui's own script. The toolkit's sources are in
# third_party/hui; the clone is only for that script.
KIT="${KIT_DIR:-$HOME/ps5-homebrew-ui}"
KIT_COMMIT=4bd9425
clone_pinned "$KIT" "$KIT_COMMIT" "${KIT_REPOS[@]}"
git -C "$KIT" checkout -q "$KIT_COMMIT"

# The toolkit's script downloads the SDK from github.com/blackbearreloaded, which is gone. It skips the download when
# the archive is already in its cache with the pinned SHA-256, so the archive is put there from the first mirror that
# has it, checked against the same SHA-256 (a mirror can't change what is built).
GL_VERSION=1.0.0
GL_SHA256=f93643c04c843d56143b00951df1f8042ea7706ae9f19e4e9abf158e1ead77c5
GL_ARCHIVE="$KIT/.deps/ps5-opengl/ps5-opengl-sdk-$GL_VERSION.tar.gz"
GL_URLS=(${GL_SDK_URL:-}
    "https://github.com/blackbearreloaded/ps5-opengl/releases/download/v$GL_VERSION/ps5-opengl-sdk-$GL_VERSION.tar.gz"
    "https://github.com/BlackBearRevived/ps5-opengl/releases/download/v$GL_VERSION/ps5-opengl-sdk-$GL_VERSION.tar.gz"
    "https://github.com/KernelForgeLabs/ps5-opengl-sdk-mirror/releases/download/v$GL_VERSION/ps5-opengl-sdk-$GL_VERSION.tar.gz"
    "https://github.com/Phononenom/ps5-opengl/releases/download/v$GL_VERSION/ps5-opengl-sdk-$GL_VERSION.tar.gz"
    "https://github.com/JVK3R/ps5-opengl/releases/download/v$GL_VERSION/ps5-opengl-sdk-$GL_VERSION.tar.gz"
    "https://github.com/darkxex/ps5-opengl/releases/download/v$GL_VERSION/ps5-opengl-sdk-$GL_VERSION.tar.gz"
    "https://github.com/J7mbo/ps5-opengl/releases/download/v$GL_VERSION/ps5-opengl-sdk-$GL_VERSION.tar.gz")
if ! [ -f "$KIT/.deps/ps5-opengl/ps5-opengl-sdk-$GL_VERSION/sdk/manifest.sha256" ]; then
    mkdir -p "$(dirname "$GL_ARCHIVE")"
    for url in "${GL_URLS[@]}"; do
        sha256sum --check --status <<<"$GL_SHA256  $GL_ARCHIVE" 2>/dev/null && break
        rm -f "$GL_ARCHIVE"
        curl -fsL --retry 2 -o "$GL_ARCHIVE" "$url" 2>/dev/null && echo ">> ps5-opengl SDK: trying $url"
    done
    sha256sum --check --status <<<"$GL_SHA256  $GL_ARCHIVE" 2>/dev/null || {
        rm -f "$GL_ARCHIVE"
        echo "No mirror has ps5-opengl-sdk-$GL_VERSION.tar.gz with SHA-256 $GL_SHA256." >&2
        echo "Put it in $(dirname "$GL_ARCHIVE")/ or set GL_SDK_URL, and run again." >&2
        exit 1
    }
    echo ">> ps5-opengl SDK $GL_VERSION: checksum ok"
fi

# ---------------------------------------------------------------------------
BOILERPLATE_DIR="$BP" KIT_DIR="$KIT" bash "$HERE/gl/build.sh" PPSA77711 "Stremio"
echo
echo "Done: copy dist/PPSA77711.ffpfsc to /data/homebrew/"
echo "      (or the folder dist/PPSA77711 to /data/homebrew/PPSA77711)"
ls -la "$HERE/dist" "$HERE/dist/PPSA77711/sce_sys"
