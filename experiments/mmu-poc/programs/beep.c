// SPDX-License-Identifier: GPL-3.0-or-later
/* Tones on the speaker of the T-Deck, see usage(). */
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define VOLUME	"/sys/devices/platform/60016000.beeper/volume"
#define CONF	"/etc/beep.conf"	/* off, low or high */

static const struct {
	const char *name;
	const char *value;
} volumes[] = { { "off", "0" }, { "low", "4" }, { "high", "8" } };
#define VOLUMES (int)(sizeof(volumes) / sizeof(*volumes))

static volatile sig_atomic_t stop;

static void usage(FILE *out)
{
	fputs("usage: beep [HZ [MS]]         a tone, 100..5000 Hz, up to 10000 ms\n"
	      "       beep error             two low tones\n"
	      "       beep ready             three rising tones\n"
	      "       beep volume            show the volume\n"
	      "       beep volume off|low|high\n", out);
}

static int number(const char *s, int min, int max)
{
	char *end;
	long n = strtol(s, &end, 10);

	return *s && !*end && n >= min && n <= max ? n : -1;
}

/* By its name or its value. */
static int find_volume(const char *s)
{
	int i;

	for (i = 0; i < VOLUMES; i++)
		if (!strcmp(s, volumes[i].name) || !strcmp(s, volumes[i].value))
			return i;
	return -1;
}

static int read_word(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = read(fd, buf, size - 1);
	close(fd);
	if (n <= 0)
		return -1;
	buf[n] = 0;
	buf[strcspn(buf, "\n")] = 0;
	return 0;
}

static int write_word(const char *path, const char *word, int flags)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC | flags, 0644);
	char line[16];
	int n = snprintf(line, sizeof(line), "%s\n", word), ok;

	if (fd < 0)
		return -1;
	ok = write(fd, line, n) == n;
	return close(fd) || !ok ? -1 : 0;
}

static int open_beeper(void)
{
	char path[24], name[32];
	int i, fd, denied = 0;

	for (i = 0; i < 8; i++) {
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		fd = open(path, O_WRONLY | O_CLOEXEC);
		if (fd < 0) {
			denied |= errno == EACCES;
			continue;
		}
		memset(name, 0, sizeof(name));
		ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
		if (!strcmp(name, "T-Deck beeper"))
			return fd;
		close(fd);
	}
	errno = denied ? EACCES : ENODEV;
	return -1;
}

static void on_signal(int sig)
{
	(void)sig;
	stop = 1;
}

static void wait_ms(int ms)
{
	struct timespec t = { ms / 1000, ms % 1000 * 1000000L };

	if (!stop)
		nanosleep(&t, NULL);	/* a signal ends it */
}

static int tone(int fd, int hz, int ms)
{
	struct input_event e[2] = {
		{ .type = EV_SND, .code = SND_TONE, .value = hz },
		{ .type = EV_SYN, .code = SYN_REPORT },
	};

	if (write(fd, e, sizeof(e)) < 0)
		return -1;
	wait_ms(ms);
	e[0].value = 0;
	return write(fd, e, sizeof(e)) < 0 ? -1 : 0;
}

/*
 * Up to three tones with a pause between them. Not from a const table: gcc
 * addresses one relative to the data, but without an MMU the constants are
 * loaded elsewhere, and zeros would be played.
 */
static int play(int pause, int hz1, int ms1, int hz2, int ms2, int hz3, int ms3)
{
	struct sigaction sa = { .sa_handler = on_signal };
	int notes[] = { hz1, ms1, hz2, ms2, hz3, ms3 };
	int fd = open_beeper(), ret = 0, i;

	if (fd < 0) {
		perror("beep");
		return 1;
	}
	/* never leave it on */
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	for (i = 0; i < 3 && notes[2 * i] && !ret && !stop; i++) {
		if (i)
			wait_ms(pause);
		ret = tone(fd, notes[2 * i], notes[2 * i + 1]);
	}
	if (ret)
		perror("beep");
	close(fd);
	return !!ret;
}

static int set_volume(const char *s)
{
	int i = find_volume(s);

	if (i < 0) {
		usage(stderr);
		return 2;
	}
	if (write_word(VOLUME, volumes[i].value, 0) ||
	    write_word(CONF, volumes[i].name, O_CREAT | O_TRUNC)) {
		perror("beep: volume");
		return 1;
	}
	return i ? play(0, 1000, 120, 0, 0, 0, 0) : 0;
}

static int show_volume(void)
{
	char word[16];
	int i;

	if (read_word(VOLUME, word, sizeof(word))) {
		perror("beep: volume");
		return 1;
	}
	i = find_volume(word);
	puts(i < 0 ? word : volumes[i].name);
	return 0;
}

/* At the start: the kept volume, and everybody may beep. */
static int apply(void)
{
	char word[16];
	int i = -1, fd = open_beeper();

	if (fd < 0) {
		perror("beep");
		return 1;
	}
	fchmod(fd, 0622);		/* takes nothing but tones */
	close(fd);
	if (!read_word(CONF, word, sizeof(word)))
		i = find_volume(word);
	if (i >= 0 && write_word(VOLUME, volumes[i].value, 0)) {
		perror("beep: volume");
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	int hz = 1000, ms = 150;

	if (argc == 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
		usage(stdout);
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "error"))
		return play(60, 440, 150, 330, 300, 0, 0);
	if (argc == 2 && !strcmp(argv[1], "ready"))
		return play(20, 1047, 90, 1319, 90, 1568, 180); /* C E G */
	if (argc == 2 && !strcmp(argv[1], "apply"))
		return apply();
	if (argc == 2 && !strcmp(argv[1], "volume"))
		return show_volume();
	if (argc == 3 && !strcmp(argv[1], "volume"))
		return set_volume(argv[2]);
	if (argc > 1)
		hz = number(argv[1], 100, 5000);
	if (argc > 2)
		ms = number(argv[2], 1, 10000);
	if (argc > 3 || hz < 0 || ms < 0) {
		usage(stderr);
		return 2;
	}
	return play(0, hz, ms, 0, 0, 0, 0);
}
