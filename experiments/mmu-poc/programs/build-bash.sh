#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
source_dir="$programs_out/bash-5.2.37"
(cd "$programs_out/downloads" && sha256sum -c "$programs_dir/shell-tools.sha256")
if [[ ! -d "$source_dir" ]]; then
    tar -xzf "$programs_out/downloads/bash-5.2.37.tar.gz" -C "$programs_out"
fi
apply_program_patch "$source_dir" bash-fork.patch
apply_program_patch "$source_dir" bash-help-cross.patch
apply_program_patch "$source_dir" bash-pid-cache.patch
apply_program_patch "$source_dir" bash-vfork.patch
apply_program_patch "$source_dir" bash-pid-table.patch
apply_program_patch "$source_dir" bash-stack.patch
# Compiles the patched bgp_resize() out of jobs.c into a host fixture.
python3 "$programs_dir/test-bash-pid-cache.py" "$source_dir" "$programs_out/bash-pid-cache-test"
staging="$build_dir/build-buildroot-esp32s3_devkit_c1_16m/staging"
export CPPFLAGS="-I$staging/usr/include -DSHELL_STACK_SIZE=61440"	# as in LDFLAGS
export CFLAGS="$CFLAGS -Oz -flto --sysroot=$staging"
# The kernel adds a page to the stack: 60 KB need a block of 64, 64 KB one of 128.
export LDFLAGS="${LDFLAGS/stack-size=65536/stack-size=61440} --sysroot=$staging -L$staging/usr/lib -Wl,-rpath-link,$staging/usr/lib"
cd "$source_dir"
if [[ -f Makefile ]]; then make clean; fi
bash_cv_getcwd_malloc=yes bash_cv_job_control_missing=present \
bash_cv_sys_named_pipes=present bash_cv_func_sigsetjmp=present \
bash_cv_printf_a_format=yes bash_cv_getenv_redef=no \
ac_cv_func_fork=yes ac_cv_func_fork_works=yes ac_cv_func_vfork=no \
ac_cv_lib_dl_dlopen=no ac_cv_func_dlopen=no ac_cv_func_dlsym=no ac_cv_func_dlclose=no \
CC_FOR_BUILD=cc CFLAGS_FOR_BUILD='-O2 -std=gnu17 -include stdint.h' ./configure --host=xtensa-linux --build="$(sh ./support/config.guess)" \
    --prefix=/usr --bindir=/bin --without-bash-malloc --with-curses \
    --disable-nls --disable-rpath --disable-profiling --enable-separate-helpfiles
make -j"${JOBS:-4}" LOCAL_LDFLAGS= bash
make -C builtins helpdoc
install -m 755 bash "$programs_out/bash.debug"
"$prefix-strip" --strip-unneeded -R .xt.prop -R .xt.lit -o "$programs_out/bash" bash
"$prefix-size" "$programs_out/bash"
# Without a free block of 128 KB a larger bash does not start, and nobody can log in.
read -r data stack < <("$prefix-readelf" -lW "$programs_out/bash" |
    awk '$1 == "LOAD" && / RW / { data = $6 } $1 == "GNU_STACK" { stack = $6 } END { print data, stack }')
echo "data $((data)), stack $((stack))"
if (( data == 0 || data > 65536 || stack == 0 || stack > 61440 )); then
    echo "bash needs a block of 128 KB"; exit 1
fi
"$prefix-readelf" -d "$programs_out/bash" | sed -n '/NEEDED/p'
