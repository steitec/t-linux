#!/bin/bash
# The files of a release, named and with checksums, from the artifacts of build/reproduce.sh.
# Usage: build/release-files.sh ARTIFACTS OUTPUT
set -euo pipefail
ART=$(realpath "${1:?directory with the artifacts}")
OUT=${2:?directory for the release}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
VER=$(cat "$ROOT/new-files/board/espressif/esp32s3/rootfs_overlay/usr/share/t-linux/version")
(cd "$ART" && sha256sum --quiet -c SHA256SUMS)
mkdir "$OUT"
while read -r from to; do
    cp "$ART/$from" "$OUT/t-linux-v$VER-$to.bin"
done <<LIST
linux-esp32s3-native-full.bin full
bootloader.bin bootloader
network_adapter.bin firmware
xipImage linux
rootfs.cramfs rootfs
LIST
(cd "$OUT" && sha256sum ./*.bin | sed 's# \./# #' > SHA256SUMS && cat SHA256SUMS)
