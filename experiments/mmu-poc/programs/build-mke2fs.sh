#!/usr/bin/env bash
# mke2fs for "sd setup". Buildroot offers e2fsprogs only with an MMU.
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
version=1.47.0
archive="$programs_out/e2fsprogs-$version.tar.xz"
echo "144af53f2bbd921cef6f8bea88bb9faddca865da3fbc657cc9b4d2001097d5db  $archive" | sha256sum -c -
source_dir="$programs_out/e2fsprogs-$version"
if [[ ! -d "$source_dir" ]]; then tar -xJf "$archive" -C "$programs_out"; fi
mkdir -p "$source_dir/build-esp32"
cd "$source_dir/build-esp32"
if [[ ! -f Makefile ]]; then
    ../configure --build="$(cc -dumpmachine)" --host=xtensa-esp32s3-linux-uclibcfdpic \
        BUILD_CC=cc --disable-nls --disable-tls --disable-uuidd --disable-fsck \
        --disable-debugfs --disable-imager --disable-resizer --disable-defrag \
        --disable-e2initrd-helper --disable-testio-debug --disable-tdb \
        --disable-mmp --disable-bmap-stats --disable-fuse2fs --without-libarchive \
        --with-udev-rules-dir=no --with-crond-dir=no --with-systemd-unit-dir=no
fi
# not all libs: libss forks
make subs
for lib in et uuid blkid ext2fs support e2p; do make -j"${JOBS:-4}" -C "lib/$lib" all; done
make -j"${JOBS:-4}" -C misc mke2fs
"$prefix-strip" --strip-unneeded -R .xt.prop -R .xt.lit -o "$programs_out/mke2fs" misc/mke2fs
"$prefix-size" "$programs_out/mke2fs"
