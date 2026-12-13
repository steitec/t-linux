patch -p1 -F0 < "$APP/t-deck.patch"
cp "$APP/narrow.h" src/
# uClibc of the image has no fts
fts=$(echo "$EXTRA"/musl-fts-*)
printf '#define HAVE_DECL_MAX 1\n#define HAVE_DECL_UINTMAX_MAX 1\n#define HAVE_DIRFD 1\n' > "$fts/config.h"
"$CC" $CFLAGS -D_GNU_SOURCE -I"$fts" -c "$fts/fts.c" -o fts.o
# the thread functions are in libc
mkdir stub && "$AR" rc stub/libpthread.a
make CC="$CC" CFLAGS="$CFLAGS -I$fts" CFLAGS_OPTIMIZATION=-Os LDFLAGS="$LDFLAGS -Lstub" \
    LDLIBS="fts.o -lncurses -latomic $LIBS" \
    O_NORL=1 O_NOLC=1 O_NOX11=1 O_NOFIFO=1 O_NOMOUSE=1 O_NOUG=1 nnn
program nnn
mkdir -p "$DEST/share/licenses"
cp "$fts/COPYING" "$DEST/share/licenses/musl-fts"
