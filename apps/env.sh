# Settings for all packages. Sourced by build/build-apps.sh inside the container,
# then build.sh of the package runs in its unpacked source and fills $DEST.
source /work/Linux-on-esp32-S3/experiments/mmu-poc/programs/env.sh
staging=$build_dir/build-buildroot-esp32s3_devkit_c1_16m/staging
# uClibc hides fork() without an MMU; libfork has it
cat > /tmp/fork.h <<'H'
#ifndef __ASSEMBLER__
int fork(void);
#endif
H
# Not -Oz -flto: lua and jq calculated wrong with it.
export CFLAGS="$CFLAGS --sysroot=$staging -I$staging/usr/include -include /tmp/fork.h"
# The kernel adds a page to the stack: 60 KB need a block of 64, 64 KB one of 128.
export LDFLAGS="${LDFLAGS/stack-size=65536/stack-size=61440} --sysroot=$staging -L$staging/usr/lib -Wl,-rpath-link,$staging/usr/lib"
export PKG_CONFIG=false	# would find the libraries of the container

# program FILE: stripped into bin/ of the package
program() {
    mkdir -p "$DEST/bin"
    "$prefix-strip" --strip-unneeded -R .xt.prop -R .xt.lit -o "$DEST/bin/${1##*/}" "$1"
}

# library FILE: the same for lib/. The program needs -Wl,-rpath,/home/apps/NAME/lib
library() {
    mkdir -p "$DEST/lib"
    "$prefix-strip" --strip-unneeded -R .xt.prop -R .xt.lit -o "$DEST/lib/${1##*/}" "$1"
}
