# no_clash is not needed, everything but main() is static
"$CC" $CFLAGS -Wall -Wextra $LDFLAGS irc.c -lcurl -lmbedtls -lmbedx509 -lmbedcrypto $LIBS -o irc
program irc
