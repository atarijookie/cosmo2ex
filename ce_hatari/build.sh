#!/bin/bash
# build.sh - Hatari with the CosmosEx device. Result: build/hatari/src/hatari (runs on the host, Debian bookworm).
#
#   ./build.sh               build (the Hatari sources are prepared on the first run, then kept with any edits)
#   ./build.sh --clean-src   prepare the Hatari sources again: HATARI_COMMIT + patches/*.patch (drops edits there)
#   ./build.sh --save-patch  store the edits of build/hatari-src as patches/0001-ce-hooks.patch
#
# Hatari sources: $HATARI_SRC (a git clone, default /shared/third_party_projects/hatari), cloned from GitHub when
# it doesn't exist. The compiling runs in the ce-hatari-builder container (docker/Dockerfile).
set -e

HERE=$(cd "$(dirname "$0")"; pwd)
REPO=$(cd "$HERE/.."; pwd)
COMMIT=$(cat "$HERE/HATARI_COMMIT")
HATARI_SRC=${HATARI_SRC:-/shared/third_party_projects/hatari}
SRC=$HERE/build/hatari-src
PATCH=$HERE/patches/0001-ce-hooks.patch
IMAGE=ce-hatari-builder

prepare_src() {
    if [ ! -d "$HATARI_SRC/.git" ]; then
        HATARI_SRC=$HERE/build/hatari-git
        [ -d "$HATARI_SRC/.git" ] || git clone https://github.com/hatari/hatari.git "$HATARI_SRC"
    fi
    git -C "$HATARI_SRC" cat-file -e "$COMMIT^{commit}" 2>/dev/null || git -C "$HATARI_SRC" fetch origin

    echo "preparing Hatari sources $COMMIT from $HATARI_SRC"
    rm -rf "$SRC"
    mkdir -p "$SRC"
    git -C "$HATARI_SRC" archive "$COMMIT" | tar -x -C "$SRC"

    # own git repo, so the edits can be turned into the patch again
    git -C "$SRC" init -q
    git -C "$SRC" add -A
    git -C "$SRC" -c user.name=ce -c user.email=ce@localhost commit -q -m "hatari $COMMIT"

    for p in "$HERE"/patches/*.patch; do
        [ -e "$p" ] || continue
        echo "applying $(basename "$p")"
        git -C "$SRC" apply "$p"
    done
    echo "$COMMIT" > "$SRC/.ce_commit"
}

case "$1" in
    --save-patch)
        git -C "$SRC" add -A -- . ':!.ce_commit'
        git -C "$SRC" diff --cached > "$PATCH"
        git -C "$SRC" reset -q
        echo "saved $PATCH ($(grep -c '^diff' "$PATCH") files)"
        exit 0
        ;;
    --clean-src)
        prepare_src
        ;;
    *)
        if [ ! -f "$SRC/.ce_commit" ] || [ "$(cat "$SRC/.ce_commit")" != "$COMMIT" ]; then
            prepare_src
        fi
        ;;
esac

docker image inspect $IMAGE >/dev/null 2>&1 || docker build -t $IMAGE "$HERE/docker"

docker run --rm --user "$(id -u):$(id -g)" -v "$REPO:$REPO" -w "$HERE" $IMAGE bash -c "
    set -e
    make -s
    cmake -S build/hatari-src -B build/hatari -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCE_HATARI_DIR=$HERE >/dev/null 2>&1
    if ! cmake --build build/hatari -j\$(nproc) --target hatari > build/hatari-build.log 2>&1; then
        grep -E 'error|Error' build/hatari-build.log | head -30
        echo 'BUILD FAILED - see build/hatari-build.log'
        exit 1
    fi
    grep -E 'warning: .*ce_hatari' build/hatari-build.log || true
"

ls -l "$HERE/build/hatari/src/hatari"
