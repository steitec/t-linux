#!/usr/bin/env bash
# The menu of the T-Deck.
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
warn='-std=gnu17 -Wall -Wextra -Werror -Wno-missing-field-initializers'
mkdir -p "$programs_out"
cc $warn -O2 "$programs_dir/tmenu-test.c" -o "$programs_out/tmenu-test-host"
"$programs_out/tmenu-test-host"
# without an MMU the whole stack is taken from the RAM, so keep it small
"$CC" $CFLAGS -Oz -flto $warn "$programs_dir/tmenu.c" \
    ${LDFLAGS/stack-size=65536/stack-size=12288} -o "$programs_out/tmenu"
"$prefix-strip" --strip-unneeded -R .xt.prop -R .xt.lit "$programs_out/tmenu"
"$prefix-size" "$programs_out/tmenu"
