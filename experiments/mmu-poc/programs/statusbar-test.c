// SPDX-License-Identifier: GPL-3.0-or-later
#define main statusbar_main
#include "statusbar.c"
#undef main
#include <assert.h>

static void check(struct state s, const char *want)
{
	char line[64];

	format_status(line, sizeof(line), &s);
	if (strcmp(line, want)) {
		fprintf(stderr, "got '%s', want '%s'\n", line, want);
		exit(1);
	}
}

int main(void)
{
	check((struct state){ 1, 7, 5, 1, 0, 87 }, "07:05\tT-Linux\tWLAN  87%");
	check((struct state){ 0, 7, 5, 0, 0, 100 }, "--:--\tT-Linux\t~WLAN~  100%");
	check((struct state){ 1, 23, 59, 1, 1, 87 }, "23:59\tT-Linux\tWLAN  l\x84" "dt");
	check((struct state){ 1, 0, 0, 1, 0, -1 }, "00:00\tT-Linux\tWLAN");
	assert(wait_ms(&(struct timespec){ 120, 0 }) == 10000);
	assert(wait_ms(&(struct timespec){ 175, 0 }) == 5001);
	assert(wait_ms(&(struct timespec){ 179, 999999999 }) == 2);
	puts("PASS: statusbar");
	return 0;
}
