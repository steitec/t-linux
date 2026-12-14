#!/usr/bin/env bash
# The GPS receiver of the T-Deck Plus.
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
warn='-std=gnu17 -Wall -Wextra -Werror -Wno-missing-field-initializers'
mkdir -p "$programs_out"
cc $warn -O2 "$programs_dir/gps-test.c" -o "$programs_out/gps-test-host"
"$programs_out/gps-test-host"
# without an MMU the whole stack is taken from the RAM, so keep it small
"$CC" $CFLAGS -Oz -flto $warn "$programs_dir/gps.c" \
    ${LDFLAGS/stack-size=65536/stack-size=12288} -o "$programs_out/gps"
"$prefix-strip" --strip-unneeded -R .xt.prop -R .xt.lit "$programs_out/gps"
"$prefix-size" "$programs_out/gps"
