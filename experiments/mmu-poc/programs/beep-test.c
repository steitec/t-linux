// SPDX-License-Identifier: GPL-3.0-or-later
#define main beep_main
#include "beep.c"
#undef main
#undef NDEBUG
#include <assert.h>

static int run(const char *a, const char *b, const char *c)
{
	char *argv[] = { "beep", (char *)a, (char *)b, (char *)c, NULL };

	return beep_main(1 + !!a + !!b + !!c, argv);
}

int main(void)
{
	assert(number("880", 20, 5000) == 880 && number("20", 20, 5000) == 20);
	assert(number("19", 20, 5000) < 0 && number("5001", 20, 5000) < 0);
	assert(number("", 0, 9) < 0 && number("5x", 0, 9) < 0);
	assert(find_volume("off") == 0 && find_volume("4") == 1);
	assert(find_volume("high") == 2 && find_volume("5") < 0);
	freopen("/dev/null", "w", stderr);
	assert(run("x", NULL, NULL) == 2 && run("-5", NULL, NULL) == 2);
	assert(run("880", "0", NULL) == 2 && run("880", "9", "9") == 2);
	assert(run("volume", "loud", NULL) == 2 && run("error", "1", NULL) == 2);
	assert(run("99", NULL, NULL) == 2 && run("ready", "1", NULL) == 2);
	puts("PASS: beep");
	return 0;
}
