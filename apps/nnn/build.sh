patch -p1 -F0 < "$APP/t-deck.patch"
cp "$APP/narrow.h" src/
# uClibc of the image has no fts
fts=$(echo "$EXTRA"/musl-fts-*)
printf '#define HAVE_DECL_MAX 1\n#define HAVE_DECL_UINTMAX_MAX 1\n#define HAVE_DIRFD 1\n' > "$fts/config.h"
"$CC" $CFLAGS -D_GNU_SOURCE -I"$fts" -c "$fts/fts.c" -o fts.o
# Four contexts instead of eight: 34 KB less, and the data fits into 64 KB.
sed -i 's/^#define CTX_MAX 8$/#define CTX_MAX 4/' src/nnn.c
grep -q '^#define CTX_MAX 4$' src/nnn.c
# Cyan: the blue of the console is too dark to read.
sed -i 's/^\t*\*pcode = 4;$/*pcode = 6;/' src/nnn.c
grep -q '^\*pcode = 6;$' src/nnn.c
# In one piece the code has 100 KB, and only blocks of 64 KB are always there.
sed -E 's/^(alignas\(max_align_t\) )?static (inline )?/\1/' src/nnn.c > src/global.c
sed -i "s/^static inline //" src/narrow.h
"$CC" $CFLAGS -std=c11 -D_GNU_SOURCE -I"$fts" -DNORL -DNOLC -DNOX11 -DNOFIFO -DNOMOUSE -DNOUG -S src/global.c -o all.s
python3 /apps/split_asm.py all.s nnn.s nnn-1.s nnn-2.s
"$CC" $CFLAGS -x assembler -c nnn.s -o nnn.o
for part in nnn-1 nnn-2; do
    "$CC" $CFLAGS -x assembler -c $part.s -o $part.o
    "$CC" $CFLAGS $LDFLAGS -shared -Wl,-soname,lib$part.so $part.o -lncurses $LIBS -o lib$part.so
    library lib$part.so
done
"$CC" $CFLAGS $LDFLAGS -rdynamic -Wl,-rpath,/home/apps/nnn/lib nnn.o fts.o ./libnnn-1.so ./libnnn-2.so -lncurses -latomic $LIBS -o nnn
no_clash nnn libnnn-*.so
program nnn
mkdir -p "$DEST/share/licenses"
cp "$fts/COPYING" "$DEST/share/licenses/musl-fts"
