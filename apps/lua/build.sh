# The code has 190 KB. Only blocks of 128 KB are always there, so the core is a
# library of its own: each part is loaded for itself.
cd src
flags="$CFLAGS -DLUA_COMPAT_5_3 -DLUA_USE_POSIX"
core="lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes lparser lstate lstring ltable ltm lundump lvm lzio"
rest="lauxlib lbaselib lcorolib ldblib liolib lmathlib loadlib loslib lstrlib ltablib lutf8lib linit lua"
for f in $core $rest; do "$CC" $flags -c $f.c; done
"$CC" $flags -shared -Wl,-soname,liblua.so.5.4 $LDFLAGS $(printf '%s.o ' $core) $LIBS -o liblua.so.5.4
"$CC" $flags $LDFLAGS -Wl,-rpath,/home/apps/lua/lib $(printf '%s.o ' $rest) ./liblua.so.5.4 $LIBS -o lua
library liblua.so.5.4
program lua
