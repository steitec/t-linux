#!/usr/bin/env bash
# The line above the console of the T-Deck.
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
warn='-std=gnu17 -Wall -Wextra -Werror -Wno-missing-field-initializers'
mkdir -p "$programs_out"
cc $warn -O2 "$programs_dir/statusbar-test.c" -o "$programs_out/statusbar-test-host"
"$programs_out/statusbar-test-host"
# without an MMU the whole stack is taken from the RAM, so keep it small
"$CC" $CFLAGS -Oz -flto $warn "$programs_dir/statusbar.c" \
    ${LDFLAGS/stack-size=65536/stack-size=8192} -o "$programs_out/statusbar"
"$prefix-strip" --strip-unneeded -R .xt.prop -R .xt.lit "$programs_out/statusbar"
"$prefix-size" "$programs_out/statusbar"
