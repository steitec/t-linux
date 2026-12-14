# the display of the T-Deck has 53 columns
sed -i 's/min_cols = 60;/min_cols = 50;/' src/main.c
grep -q 'min_cols = 50;' src/main.c
./configure --host=xtensa-linux --build=x86_64-linux-gnu --with-ncurses \
    NCURSES_CFLAGS="-I$staging/usr/include" NCURSES_LIBS=-lncurses
make
# In one piece it has 72 KB, and only blocks of 64 KB are always there.
part=$(ls src/*.o | grep -E '/(dir_.*|path|util|exclude)\.o$')
"$CC" $CFLAGS $LDFLAGS -shared -Wl,-soname,libncdu.so $part -lncurses $LIBS -o libncdu.so
"$CC" $CFLAGS $LDFLAGS -rdynamic -Wl,-rpath,/home/apps/ncdu/lib $(ls src/*.o deps/*.o | grep -vxF "$part") \
    ./libncdu.so -lncurses $LIBS -o ncdu
no_clash ncdu libncdu.so
library libncdu.so
program ncdu
