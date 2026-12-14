# In one piece the code has 190 KB. Only blocks of 64 KB are always there, so it
# is in libraries: each one is loaded for itself.
cd src
sed -i 's/__attribute__((visibility("internal"))) extern/extern/' luaconf.h
! grep -q '^#define LUAI_FUNC.*visibility' luaconf.h
flags="$CFLAGS -DLUA_COMPAT_5_3 -DLUA_USE_POSIX"
run="ldo lobject lopcodes lstring ltable ltm lvm"
state="lapi ldebug lfunc lgc lmem lstate"
parse="lcode lctype ldump llex lparser lundump lzio"
lib="lauxlib lbaselib linit lstrlib"
more="lcorolib ldblib liolib lmathlib loadlib loslib ltablib lutf8lib"
# luaL_openlibs and the parts call each other, the program finds them all
for part in run state parse lib more; do
    for f in ${!part}; do "$CC" $flags -c $f.c; done
    "$CC" $flags -shared -Wl,-soname,liblua-$part.so $LDFLAGS $(printf '%s.o ' ${!part}) $LIBS -o liblua-$part.so
    library liblua-$part.so
done
"$CC" $flags $LDFLAGS -Wl,-rpath,/home/apps/lua/lib -Wl,--no-as-needed lua.c \
    ./liblua-*.so $LIBS -o lua
no_clash lua liblua-*.so
program lua
