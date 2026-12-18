#!/bin/bash
# Publishes a release as web flasher on the gh-pages branch, https://steitec.github.io/t-linux/
# The images come from the GitHub release of the tag.
# Usage: build/publish-web-flasher.sh v0.1.0
# Trial without publishing: RELEASE_DIR=files SITE_DIR=/tmp/site build/publish-web-flasher.sh v0.1.0
set -euo pipefail
TAG=${1:?tag, e.g. v0.1.0}
VER=${TAG#v}
REPO=steitec/t-linux
REMOTE=${REMOTE:-github}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d)
WT=
cleanup() {
    rm -rf "$TMP"
    if [ -n "$WT" ]; then git -C "$ROOT" worktree remove --force "$WT"; fi
}
trap cleanup EXIT

# Build the whole site first; nothing is touched if a step fails.
SITE=$TMP/site
mkdir "$SITE"
if [ -n "${RELEASE_DIR:-}" ]; then
    cp "$RELEASE_DIR"/t-linux-"$TAG"-*.bin "$RELEASE_DIR/SHA256SUMS" "$SITE"
else
    gh release download "$TAG" -R "$REPO" -D "$SITE" -p "t-linux-$TAG-*.bin" -p SHA256SUMS
fi
(cd "$SITE" && sha256sum -c SHA256SUMS)
sed "s/__VERSION__/$VER/" "$ROOT/web/index.html" > "$SITE/index.html"
cp "$ROOT/docs/t-deck-boot.gif" "$SITE/boot.gif"
touch "$SITE/.nojekyll"

# new_install_prompt_erase must be true: with false, ESP Web Tools erases the whole flash without asking.
manifest() {  # name, then pairs of file suffix and offset
    local name=$1 parts=""
    shift
    while [ $# -gt 0 ]; do
        [ -f "$SITE/t-linux-$TAG-$1.bin" ] || { echo "the release has no t-linux-$TAG-$1.bin"; exit 1; }
        parts+="${parts:+, }{ \"path\": \"t-linux-$TAG-$1.bin\", \"offset\": $(($2)) }"
        shift 2
    done
    cat > "$SITE/$name" <<JSON
{
  "name": "T-Linux",
  "version": "$VER",
  "new_install_prompt_erase": true,
  "new_install_improv_wait_time": 0,
  "builds": [
    { "chipFamily": "ESP32-S3", "parts": [ $parts ] }
  ]
}
JSON
}
# The offsets are those of new-files/esp-hosted/network_adapter/partition_table.esp32s3.16m8r
manifest manifest-install.json full 0x0
# The boot loader goes with an update too: it switches the flash to four data lines.
manifest manifest-update.json bootloader 0x0 firmware 0x10000 linux 0x140000 rootfs 0x540000

if [ -n "${SITE_DIR:-}" ]; then
    mkdir -p "$SITE_DIR"
    cp -a "$SITE/." "$SITE_DIR"
    echo "trial: site in $SITE_DIR, nothing published"
    exit 0
fi

WT=$(mktemp -d)
if git -C "$ROOT" fetch -q "$REMOTE" gh-pages 2>/dev/null; then
    git -C "$ROOT" worktree add -q --detach "$WT" FETCH_HEAD
else    # the first time
    git -C "$ROOT" worktree add -q --detach "$WT"
    git -C "$WT" checkout -q --orphan gh-pages-first
fi
git -C "$WT" rm -rqf --ignore-unmatch -- . ':!apps'	# apps/ is from publish-apps.sh
cp -a "$SITE/." "$WT"
git -C "$WT" add -A
git -C "$WT" commit -qm "Web flasher for T-Linux $VER"
git -C "$WT" push -q "$REMOTE" HEAD:refs/heads/gh-pages
echo "published $TAG to gh-pages"
