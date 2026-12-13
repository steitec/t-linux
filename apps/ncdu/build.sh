# the display of the T-Deck has 53 columns
sed -i 's/min_cols = 60;/min_cols = 50;/' src/main.c
grep -q 'min_cols = 50;' src/main.c
./configure --host=xtensa-linux --build=x86_64-linux-gnu --with-ncurses \
    NCURSES_CFLAGS="-I$staging/usr/include" NCURSES_LIBS=-lncurses
make
program ncdu
