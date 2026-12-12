// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Time, WiFi and battery for the line above the T-Deck's console. The display
 * driver draws it: "left\tcentre\tright", '~' switches to grey and back.
 */
#include <fcntl.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define STATUS "/sys/class/graphics/fb0/status"
#define SUPPLY "/sys/class/power_supply/battery/"
#define WLAN "espsta0"
#define CLOCK_SET "/run/clock-set"	/* NTP has answered */
#define LOOK_AGAIN 10			/* seconds, for WiFi and battery */

struct state {
	int clock_ok, hour, minute;
	int wlan;
	int charging, percent;		/* percent < 0: no battery reading */
};

static void format_status(char *line, size_t size, const struct state *s)
{
	char clock[16] = "--:--", battery[16] = "";

	if (s->clock_ok)
		snprintf(clock, sizeof(clock), "%02d:%02d", s->hour, s->minute);
	if (s->charging)
		strcpy(battery, "  l\x84" "dt");	/* CP437, the font's */
	else if (s->percent >= 0)
		snprintf(battery, sizeof(battery), "  %d%%", s->percent);
	snprintf(line, size, "%s\tT-Linux\t%s%s", clock,
		 s->wlan ? "WLAN" : "~WLAN~", battery);
}

/* Until the next minute, but look at WiFi and battery in between. */
static int wait_ms(const struct timespec *now)
{
	int s = 60 - now->tv_sec % 60;

	return s > LOOK_AGAIN ? LOOK_AGAIN * 1000 :
				s * 1000 - (int)(now->tv_nsec / 1000000) + 1;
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

/* Like T-Boot: connected means it has an address. */
static int wlan_up(void)
{
	struct ifreq ifr = { .ifr_name = WLAN };
	char word[8];
	int fd, ok;

	if (read_word("/sys/class/net/" WLAN "/carrier", word, sizeof(word)) ||
	    strcmp(word, "1"))
		return 0;
	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return 0;
	ok = ioctl(fd, SIOCGIFADDR, &ifr) == 0;
	close(fd);
	return ok;
}

/* Distance of the clock from the time since the start: moves when it is set. */
static long long clock_offset(void)
{
	struct timespec real, up;

	clock_gettime(CLOCK_REALTIME, &real);
	clock_gettime(CLOCK_MONOTONIC, &up);
	return (long long)real.tv_sec - up.tv_sec;
}

int main(void)
{
	long long start = clock_offset();
	char line[64], shown[64] = "", word[24];
	struct state s = { 0 };
	struct timespec now;
	struct pollfd p = { .events = POLLPRI };
	ssize_t n;

	p.fd = open(STATUS, O_RDWR | O_CLOEXEC);
	if (p.fd < 0) {
		perror(STATUS);
		return 1;
	}
	for (;;) {
		n = pread(p.fd, word, sizeof(word) - 1, 0);
		if (n > 0 && !strncmp(word, "off", 3)) {
			poll(&p, 1, -1);	/* nobody looks */
			continue;
		}
		/*
		 * After the start the clock only has the time of the last
		 * shutdown. Believe it once NTP or somebody has set it.
		 */
		if (!s.clock_ok)
			s.clock_ok = !access(CLOCK_SET, F_OK) ||
				     llabs(clock_offset() - start) > 2;
		clock_gettime(CLOCK_REALTIME, &now);
		struct tm *tm = localtime(&now.tv_sec);
		s.hour = tm->tm_hour;
		s.minute = tm->tm_min;
		s.wlan = wlan_up();
		s.charging = !read_word(SUPPLY "status", word, sizeof(word)) &&
			     !strcmp(word, "Charging");
		s.percent = read_word(SUPPLY "capacity", word, sizeof(word)) ?
			    -1 : atoi(word);
		format_status(line, sizeof(line), &s);
		if (strcmp(line, shown) &&
		    pwrite(p.fd, line, strlen(line), 0) > 0)
			strcpy(shown, line);
		poll(&p, 1, wait_ms(&now));
	}
}
