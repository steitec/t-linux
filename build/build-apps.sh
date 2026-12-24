#!/bin/bash
# Builds the packages of the app catalog with the toolchain of a finished image build.
# Usage: build/build-apps.sh build-output/reproduce.XXXXXX OUTPUT [NAME...]
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WORK=$(realpath "${1:?directory of an image build}")
OUT=${2:?directory for the packages}
shift 2
mkdir -p "$OUT" "$ROOT/build-output/apps-src"
OUT=$(realpath "$OUT")
SRC=$ROOT/build-output/apps-src
IMAGE=$(cat "$WORK/container-image-id.txt")
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
[ $# -gt 0 ] || set -- $(cd "$ROOT/apps" && ls */app.conf | cut -d / -f 1)

cramfsck=$WORK/refs/esp32-linux-build/build/build-buildroot-esp32s3_devkit_c1_16m/host/bin/cramfsck
"$cramfsck" -v "$WORK/artifacts/rootfs.cramfs" | sed -nE 's#.* (/usr)?/lib/([^/ ]+\.so[^/ ]*)( .*)?$#\2#p' > "$TMP/libs"
grep -qx libc.so.0 "$TMP/libs"

fetch() {  # url, sha256, file
    if [ ! -f "$3" ]; then
        curl -fsSL --retry 3 -o "$3.part" "$1"
        mv "$3.part" "$3"
    fi
    echo "$2  $3" | sha256sum -c --quiet
}

for name in "$@"; do
    echo "== $name"
    (
        URL= EXTRA_URL=
        source "$ROOT/apps/$name/app.conf"
        dir=$TMP/$name
        mkdir -p "$dir/src" "$dir/extra" "$dir/tree/share/licenses"
        if [ -n "$URL" ]; then
            fetch "$URL" "$SHA256" "$SRC/$name-$VERSION.tar.gz"
            tar -xzf "$SRC/$name-$VERSION.tar.gz" -C "$dir/src" --strip-components=1
        else    # a program of our own, its source is next to app.conf
            cp "$ROOT/apps/$name"/* "$ROOT/LICENSE" "$dir/src"
        fi
        if [ -n "$EXTRA_URL" ]; then
            fetch "$EXTRA_URL" "$EXTRA_SHA256" "$SRC/${EXTRA_URL##*/}"
            tar -xzf "$SRC/${EXTRA_URL##*/}" -C "$dir/extra"
        fi
        cp "$dir/src/$LICENSE" "$dir/tree/share/licenses/$name"
        docker run --rm --network none --user "$(id -u):$(id -g)" --entrypoint bash \
            -v "$WORK:/work:ro" -v "$ROOT/apps:/apps:ro" -v "$dir:/build" -w /build/src \
            -e APP="/apps/$name" -e DEST=/build/tree -e EXTRA=/build/extra "$IMAGE" \
            -c 'set -eo pipefail; source /apps/env.sh; source "$APP/build.sh"' > "$dir/log" 2>&1 ||
            { tail -30 "$dir/log"; exit 1; }
        python3 "$ROOT/build/app_packages.py" pack --name "$name" --tree "$dir/tree" \
            --conf "$ROOT/apps/$name/app.conf" --libs "$TMP/libs" --out "$OUT"
    )
done
python3 "$ROOT/build/app_packages.py" index --out "$OUT"
cat "$OUT/index.txt"
