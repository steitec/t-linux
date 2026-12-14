// SPDX-License-Identifier: GPL-3.0-or-later
/* The GPS receiver of the T-Deck Plus, see usage(). */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define PORT	"/dev/ttyS0"
#define USABLE	18	/* dB; while it searches, a receiver reports noise of 6 to 14 dB too */

struct gps {
	long long time;		/* UTC, 0: not known */
	int fix;
	int lat, lon;		/* millionths of a degree */
	int alt;		/* cm */
	int has_alt;
	int speed;		/* thousandths of a knot */
	int course;		/* thousandths of a degree, -1: standing */
	int hdop;		/* hundredths */
	int used;
	struct seen {		/* satellites with a usable signal, by system */
		char system;
		int count, best, old;	/* old: from the second before */
		unsigned char id[32];
	} seen[6];
};

static volatile sig_atomic_t stop;

static void usage(FILE *out)
{
	fputs("usage: gps                 position, speed and time, until q\n"
	      "       gps position [SEC]  waits for a position and prints it:\n"
	      "                           latitude longitude altitude; SEC is 300\n"
	      "       gps time            sets the clock, without a network\n"
	      "       gps raw             what the receiver says (NMEA)\n", out);
}

static int hex(int c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 :
	       c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* Cuts a sentence into its fields, 0 if the checksum is wrong. */
static int split(char *line, char **field, int max)
{
	unsigned char sum = 0;
	char *p;
	int n = 0;

	if (*line++ != '$')
		return 0;
	for (p = line; *p && *p != '*'; p++)
		sum ^= *p;
	if (*p != '*' || hex(p[1]) < 0 || hex(p[1]) * 16 + hex(p[2]) != sum)
		return 0;
	*p = 0;
	for (field[n++] = line; (line = strchr(line, ',')) && n < max; field[n++] = line)
		*line++ = 0;
	return n;
}

/* "12.345" with 2 digits after the point is 1234; what is no number is 0. */
static int fixed(const char *s, int digits)
{
	int minus = *s == '-', point = 0;
	long long n = 0;

	for (s += minus; (*s >= '0' && *s <= '9') || (*s == '.' && !point); s++) {
		if (*s == '.') {
			point = 1;
			continue;
		}
		if (point && !digits)
			break;
		digits -= point;
		n = n * 10 + *s - '0';
		if (n > 2000000000)
			return 0;
	}
	while (digits-- > 0)
		n *= 10;
	if (n > 2000000000)
		return 0;
	return minus ? -n : n;
}

/* Degrees and minutes, 5230.12345, to millionths of a degree; NOWHERE if wrong. */
#define NOWHERE	2000000000
static int degrees(const char *s, const char *side, int max)
{
	int n = fixed(s, 0), minutes;
	const char *point = strchr(s, '.');
	char part[16];

	if (!*s || n < 0 || n % 100 > 59 || n / 100 > max)
		return NOWHERE;
	/* the minutes alone, for the size of an int */
	snprintf(part, sizeof(part), "%d%.8s", n % 100, point ? point : "");
	minutes = fixed(part, 6);
	n = n / 100 * 1000000 + (minutes + 30) / 60;
	return *side == 'S' || *side == 'W' ? -n : n;
}

static int two(const char *s)
{
	return s[0] >= '0' && s[0] <= '9' && s[1] >= '0' && s[1] <= '9' ?
	       (s[0] - '0') * 10 + s[1] - '0' : -1;
}

/* 063350.00 and 141226 */
static long long when(const char *clock, const char *date)
{
	int h, m, s, day, month, year;
	long long days;

	if (strlen(clock) < 6 || strlen(date) != 6)
		return 0;
	h = two(clock);
	m = two(clock + 2);
	s = two(clock + 4);
	day = two(date);
	month = two(date + 2);
	year = two(date + 4) + 2000;
	if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 60 || day < 1 || day > 31 ||
	    month < 1 || month > 12 || year < 2026)	/* a receiver that has lost it starts in the past */
		return 0;
	/* years that begin in March */
	year -= month <= 2;
	days = 365LL * year + year / 4 - year / 100 + year / 400 +
	       (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1 - 719468;
	return days * 86400 + h * 3600 + m * 60 + s;
}

/* Satellites in view, up to four in a sentence. Only those with a usable signal count. */
static void satellites(struct gps *g, char **field, int n)
{
	int i, id, level;
	struct seen *s = g->seen;

	for (i = 0; i < 6 && s->system && s->system != field[0][1]; i++)
		s++;
	if (i == 6 || n < 4)
		return;
	/* a receiver may send several lists a second, u-blox one without levels */
	if (!s->system || s->old) {
		memset(s, 0, sizeof(*s));
		s->system = field[0][1];
	}
	for (i = 4; i + 3 < n; i += 4) {
		id = fixed(field[i], 0) & 255;
		level = fixed(field[i + 3], 0);
		if (level < USABLE || s->id[id / 8] & 1 << id % 8)
			continue;
		s->id[id / 8] |= 1 << id % 8;
		s->count++;
		if (level > s->best)
			s->best = level;
	}
}

/* 1 if it was a sentence, also one that is of no use. */
static int parse(struct gps *g, char *line)
{
	char *field[24];
	int i, n = split(line, field, 24);
	const char *kind;

	if (!n)
		return 0;
	if (strlen(field[0]) != 5 || field[0][0] != 'G')
		return 1;
	kind = field[0] + 2;
	if (!strcmp(kind, "RMC") && n >= 10) {
		for (i = 0; i < 6; i++)
			g->seen[i].old = 1;
		g->time = when(field[1], field[9]);
		g->speed = fixed(field[7], 3);
		g->course = *field[8] ? fixed(field[8], 3) : -1;
	} else if (!strcmp(kind, "GGA") && n >= 10) {
		int lat = degrees(field[2], field[3], 90), lon = degrees(field[4], field[5], 180);

		g->fix = fixed(field[6], 0) > 0 && lat != NOWHERE && lon != NOWHERE;
		g->used = fixed(field[7], 0);
		g->hdop = fixed(field[8], 2);
		g->has_alt = g->fix && *field[9];
		if (g->fix) {
			g->lat = lat;
			g->lon = lon;
			g->alt = fixed(field[9], 2);
		}
	} else if (!strcmp(kind, "GSV")) {
		satellites(g, field, n);
	}
	return 1;
}

static void number(char *buf, size_t size, int n, int digits)
{
	int i, unit = 1;

	for (i = 0; i < digits; i++)
		unit *= 10;
	snprintf(buf, size, "%s%d.%0*d", n < 0 ? "-" : "", abs(n) / unit, digits, abs(n) % unit);
}

/* ---- the port ---- */

static int port = -1;
static struct termios port_before, keys_before;
static int keys_changed, cursor_hidden;
static char buffer[200];
static size_t filled;

static void on_signal(int sig)
{
	(void)sig;
	stop = 1;
}

static int speed(speed_t baud)
{
	struct termios t = port_before;

	cfmakeraw(&t);
	t.c_cflag |= CLOCAL | CREAD;
	t.c_cflag &= ~CRTSCTS;
	cfsetispeed(&t, baud);
	cfsetospeed(&t, baud);
	filled = 0;
	return tcsetattr(port, TCSAFLUSH, &t);
}

/* Lets a u-blox receiver list the satellites in view; others ignore it. */
static void list_satellites(int on)
{
	const char *s = on ? "\r\n$PUBX,40,GSV,0,1,0,0*58\r\n" : "\r\n$PUBX,40,GSV,0,0,0,0*59\r\n";

	if (write(port, s, strlen(s)) > 0)
		tcdrain(port);
}

static long long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* The next line: 1, or 0 after ms without one, or -1 for a key or a signal. */
static int next_line(char *line, size_t size, int ms, int keys)
{
	long long end = now_ms() + ms;

	for (;;) {
		struct pollfd p[2] = { { port, POLLIN, 0 }, { keys ? 0 : -1, POLLIN, 0 } };
		char *eol = memchr(buffer, '\n', filled), key;
		long long left = end - now_ms();
		ssize_t n;

		if (stop)
			return -1;
		if (eol) {
			size_t len = eol - buffer, rest = filled - len - 1;

			snprintf(line, size, "%.*s", (int)len, buffer);
			line[strcspn(line, "\r")] = 0;
			memmove(buffer, eol + 1, rest);
			filled = rest;
			return 1;
		}
		if (filled == sizeof(buffer))	/* noise */
			filled = 0;
		if (left <= 0)
			return 0;
		if (poll(p, 2, left) < 0)
			continue;
		if (p[1].revents) {
			n = read(0, &key, 1);
			if (n <= 0 || key == 'q' || key == 'Q' || key == 27 || key == 3)
				return -1;
		}
		if (p[0].revents) {
			n = read(port, buffer + filled, sizeof(buffer) - filled);
			if (n > 0)
				filled += n;
			else if (n == 0 || (errno != EINTR && errno != EAGAIN))
				return -1;
		}
	}
}

static void close_port(void)
{
	if (keys_changed)
		tcsetattr(0, TCSANOW, &keys_before);
	if (cursor_hidden) {
		fputs("\033[?25h", stdout);
		fflush(stdout);
	}
	if (port < 0)
		return;
	list_satellites(0);
	tcsetattr(port, TCSAFLUSH, &port_before);
	close(port);
}

/* Finds out the speed: u-blox M10 38400, the older receivers 9600. */
static int open_port(void)
{
	static const speed_t speeds[] = { B38400, B9600, B115200 };
	struct sigaction sa = { .sa_handler = on_signal };
	struct gps g = { 0 };
	char line[120];
	unsigned int i;

	port = open(PORT, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (port < 0) {
		perror("gps: " PORT);
		return -1;
	}
	if (flock(port, LOCK_EX | LOCK_NB)) {
		fputs("gps: another program uses the receiver\n", stderr);
		goto out;
	}
	if (tcgetattr(port, &port_before)) {
		perror("gps: " PORT);
		goto out;
	}
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	sigaction(SIGPIPE, &sa, NULL);
	atexit(close_port);
	for (i = 0; i < 3; i++) {
		long long end = now_ms() + 2500;

		speed(speeds[i]);
		while (!stop && now_ms() < end)
			if (next_line(line, sizeof(line), end - now_ms(), 0) > 0 && parse(&g, line))
				return 0;
	}
	if (!stop)
		fputs("gps: no receiver found. The T-Deck Plus has one, the T-Deck has not.\n", stderr);
	exit(1);
out:
	close(port);
	port = -1;
	return -1;
}

/* ---- what it can do ---- */

/* At the start: not only root may use it. */
static int apply(void)
{
	if (chmod(PORT, 0666)) {
		perror("gps: " PORT);
		return 1;
	}
	return 0;
}

static int raw(void)
{
	char line[120];
	int n;

	while ((n = next_line(line, sizeof(line), 5000, 0)) >= 0)
		if (n && (puts(line) < 0 || fflush(stdout)))
			break;
	return 0;
}

static int position(int seconds)
{
	long long end = now_ms() + seconds * 1000LL;
	struct gps g = { 0 };
	char line[120], lat[16], lon[16], alt[16] = "";

	while (!stop && now_ms() < end) {
		if (next_line(line, sizeof(line), end - now_ms(), 0) <= 0)
			continue;
		parse(&g, line);
		if (!g.fix)
			continue;
		number(lat, sizeof(lat), g.lat, 6);
		number(lon, sizeof(lon), g.lon, 6);
		if (g.has_alt)
			number(alt, sizeof(alt), g.alt / 10, 1);
		printf("%s %s%s%s\n", lat, lon, *alt ? " " : "", alt);
		return 0;
	}
	if (!stop)
		fputs("gps: no position, it needs a view of the sky\n", stderr);
	return 1;
}

static int set_time(void)
{
	long long end = now_ms() + 5000;
	struct gps g = { 0 };
	struct timespec t = { 0 };
	char line[120], text[40];

	while (!stop && now_ms() < end) {
		if (next_line(line, sizeof(line), end - now_ms(), 0) <= 0)
			continue;
		parse(&g, line);
		if (!g.time)
			continue;
		t.tv_sec = g.time;
		if (clock_settime(CLOCK_REALTIME, &t)) {
			perror("gps: the clock");
			return 1;
		}
		strftime(text, sizeof(text), "%a %d %b %Y %H:%M:%S %Z", localtime(&t.tv_sec));
		puts(text);
		return 0;
	}
	if (!stop)
		fputs("gps: the receiver does not know the time yet, it needs a view of the sky\n", stderr);
	return 1;
}

static void show(FILE *out, const struct gps *g, int silent, int tty)
{
	const char *eol = tty ? "\033[K\n" : "\n";
	char n[16], text[40] = "-";
	time_t t = g->time;
	int i, seen = 0, best = 0;

	for (i = 0; i < 6; i++) {
		seen += g->seen[i].count;
		if (g->seen[i].best > best)
			best = g->seen[i].best;
	}
	if (tty)
		fputs("\033[H", out);
	fprintf(out, "%s%s", silent ? "The receiver is silent" : g->fix ? "Position found" :
		seen ? "Searching, up to 10 minutes. Let it lie still" :
		"No usable satellites, it needs a view of the sky", eol);
	fputs(eol, out);
	number(n, sizeof(n), abs(g->lat), 6);
	fprintf(out, "Latitude    %s%s%s", g->fix ? n : "-", !g->fix ? "" : g->lat < 0 ? " S" : " N", eol);
	number(n, sizeof(n), abs(g->lon), 6);
	fprintf(out, "Longitude   %s%s%s", g->fix ? n : "-", !g->fix ? "" : g->lon < 0 ? " W" : " E", eol);
	if (g->has_alt)
		fprintf(out, "Altitude    %d m%s", g->alt / 100, eol);
	else
		fprintf(out, "Altitude    -%s", eol);
	/* thousandths of a knot to tenths of a km/h */
	number(n, sizeof(n), (int)(g->speed * 1852LL / 100000), 1);
	if (!g->fix)
		fprintf(out, "Speed       -%s", eol);
	else if (g->course >= 0)
		fprintf(out, "Speed       %s km/h, course %d%s", n, g->course / 1000, eol);
	else
		fprintf(out, "Speed       %s km/h%s", n, eol);
	fprintf(out, "Satellites  %d usable", seen);
	if (seen)
		fprintf(out, " (best %d dB)", best);
	fprintf(out, ", %d used%s", g->used, eol);
	if (g->fix) {
		number(n, sizeof(n), g->hdop, 2);
		fprintf(out, "HDOP        %s%s%s", n, g->hdop <= 200 ? ", good" :
			g->hdop <= 500 ? ", fair" : ", poor", eol);
	} else {
		fprintf(out, "HDOP        -%s", eol);
	}
	if (g->time)
		strftime(text, sizeof(text), "%d %b %Y %H:%M:%S %Z", localtime(&t));
	fprintf(out, "Time        %s%s", text, eol);
	if (tty)
		fprintf(out, "%sq ends%s\033[J", eol, eol);
	fflush(out);
}

/* On a terminal again and again, otherwise once. */
static int live(void)
{
	int tty = isatty(1), keys = isatty(0), n, fresh = 0;
	struct gps g = { 0 };
	char line[120];
	long long start = now_ms(), last = start;

	if (tty && keys && !tcgetattr(0, &keys_before)) {
		struct termios t = keys_before;

		t.c_lflag &= ~(ICANON | ECHO);
		keys_changed = !tcsetattr(0, TCSANOW, &t);
	}
	list_satellites(1);
	if (tty) {
		fputs("\033[2J\033[?25l", stdout);	/* no cursor */
		cursor_hidden = 1;
	}
	/* the sentences of a second come at once, then there is a pause */
	while ((n = next_line(line, sizeof(line), 200, tty && keys)) >= 0) {
		if (n) {
			fresh |= parse(&g, line);
			continue;
		}
		if (fresh) {
			last = now_ms();
		} else if (now_ms() - last < 4000) {
			continue;
		} else {
			memset(&g, 0, sizeof(g));
			last = now_ms();
		}
		if (tty || now_ms() - start > 2500) {
			show(stdout, &g, !fresh, tty);
			if (!tty)
				return !fresh;
		}
		fresh = 0;
	}
	return 0;
}

int main(int argc, char **argv)
{
	int seconds = 300;

	if (argc == 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help"))) {
		usage(stdout);
		return 0;
	}
	if (argc == 1)
		return open_port() ? 1 : live();
	if (argc == 2 && !strcmp(argv[1], "apply"))
		return apply();
	if (argc == 2 && !strcmp(argv[1], "raw"))
		return open_port() ? 1 : raw();
	if (argc == 2 && !strcmp(argv[1], "time"))
		return open_port() ? 1 : set_time();
	if (argc == 3)
		seconds = fixed(argv[2], 0);
	if ((argc == 2 || argc == 3) && !strcmp(argv[1], "position") && seconds > 0 && seconds <= 86400)
		return open_port() ? 1 : position(seconds);
	usage(stderr);
	return 2;
}
