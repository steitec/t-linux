#!/usr/bin/env bash
# Tones on the speaker of the T-Deck.
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/env.sh"
warn='-std=gnu17 -Wall -Wextra -Werror -Wno-missing-field-initializers'
mkdir -p "$programs_out"
cc $warn -O2 "$programs_dir/beep-test.c" -o "$programs_out/beep-test-host"
"$programs_out/beep-test-host"
# without an MMU the whole stack is taken from the RAM, so keep it small
"$CC" $CFLAGS -Oz -flto $warn "$programs_dir/beep.c" \
    ${LDFLAGS/stack-size=65536/stack-size=8192} -o "$programs_out/beep"
"$prefix-strip" --strip-unneeded -R .xt.prop -R .xt.lit "$programs_out/beep"
"$prefix-size" "$programs_out/beep"
