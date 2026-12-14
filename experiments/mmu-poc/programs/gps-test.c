// SPDX-License-Identifier: GPL-3.0-or-later
#define main gps_main
#include "gps.c"
#undef main
#undef NDEBUG
#include <assert.h>

/* with the right checksum */
static int say(struct gps *g, const char *text)
{
	char line[160];
	unsigned char sum = 0;
	const char *p;

	for (p = text; *p; p++)
		sum ^= *p;
	snprintf(line, sizeof(line), "$%s*%02X", text, sum);
	return parse(g, line);
}

static int bad(const char *text)
{
	struct gps g = { 0 };
	char line[160];

	snprintf(line, sizeof(line), "%s", text);
	return !parse(&g, line) && !g.time && !g.fix;
}

static int wide;		/* nonsense may be wider than the display */

static const char *screen(const struct gps *g, int silent)
{
	static char text[1000];
	FILE *f = fmemopen(text, sizeof(text), "w");
	char *p, *end;

	show(f, g, silent, 0);
	fclose(f);
	for (p = text; (end = strchr(p, '\n')); p = end + 1)
		assert(wide || end - p <= 52);		/* the width of the display */
	return text;
}

int main(void)
{
	struct gps g = { 0 };
	char real[] = "$GNRMC,063350.00,V,,,,,,,141226,,,N,V*18", n[16];
	unsigned int seed = 1, i, j;

	setenv("TZ", "UTC", 1);
	/* from a T-Deck Plus, without a view of the sky */
	assert(parse(&g, real) && g.time == 1797230030 && !g.fix);
	assert(say(&g, "GNGGA,063350.00,,,,,0,00,99.99,,,,,,") && !g.fix && !g.used);
	assert(strstr(screen(&g, 0), "No usable satellites"));
	assert(strstr(screen(&g, 0), "14 Dec 2026 06:33:50"));

	assert(bad("$GNRMC,063350.00,V,,,,,,,141226,,,N,V*19") && bad("") && bad("$"));
	assert(bad("$GNRMC,063350.00,V,,,,,,,141226,,,N,V") && bad("$GNRMC*") && bad("$GNRMC*1"));

	/* satellites: noise does not count, the same one counts once */
	assert(say(&g, "GPGSV,2,1,05,05,62,266,,07,40,060,21,08,07,056,30,09,07,105,,0"));
	assert(say(&g, "GPGSV,2,2,05,08,07,056,30,0") && say(&g, "GAGSV,1,1,01,08,10,100,44,0"));
	assert(g.seen[0].count == 2 && g.seen[1].count == 1);
	assert(strstr(screen(&g, 0), "3 usable (best 44 dB), 0 used") && strstr(screen(&g, 0), "Searching"));
	assert(say(&g, "GNRMC,063351.00,V,,,,,,,141226,,,N,V"));
	assert(say(&g, "GPGSV,1,1,04,01,62,266,17,02,40,060,18,03,07,056,08,04,07,105,12,0"));
	assert(g.seen[0].count == 1 && g.seen[0].best == 18);
	/* a second list in the same second, without levels, takes nothing away */
	assert(say(&g, "GPGSV,1,1,02,01,62,266,,05,40,060,,0") && g.seen[0].count == 1);
	assert(say(&g, "GNRMC,063352.00,V,,,,,,,141226,,,N,V") && g.seen[0].count == 1);
	assert(say(&g, "GPGSV,1,1,00,0") && !g.seen[0].count && g.seen[1].count == 1);

	assert(say(&g, "GNRMC,120000.00,A,5231.20000,N,01324.60000,E,10.000,084.4,010327,,,A,V"));
	assert(say(&g, "GNGGA,120000.00,5231.20000,N,01324.60000,E,1,08,1.01,34.5,M,42.0,M,,"));
	assert(g.fix && g.lat == 52520000 && g.lon == 13410000 && g.alt == 3450 && g.used == 8);
	assert(strstr(screen(&g, 0), "Latitude    52.520000 N\nLongitude   13.410000 E\nAltitude    34 m\n"));
	assert(strstr(screen(&g, 0), "18.5 km/h, course 84\n") && strstr(screen(&g, 0), "1.01, good"));
	assert(strstr(screen(&g, 0), "01 Mar 2027 12:00:00"));
	assert(strstr(screen(&g, 1), "silent"));

	/* the southern and western halves, next to the equator too */
	assert(say(&g, "GPGGA,120000,3351.3000,S,15112.6000,W,1,04,2.5,-12.3,M,,M,,"));
	assert(g.lat == -33855000 && g.lon == -151210000 && g.alt == -1230);
	assert(strstr(screen(&g, 0), "33.855000 S\nLongitude   151.210000 W\nAltitude    -12 m"));
	assert(say(&g, "GPGGA,120000,0000.0600,S,00000.0600,W,1,04,2.5,,M,,M,,"));
	assert(g.lat == -1000 && g.lon == -1000 && !g.has_alt);
	number(n, sizeof(n), g.lat, 6);
	assert(!strcmp(n, "-0.001000"));
	assert(degrees("17959.99999", "E", 180) == 180000000);
	assert(degrees("9100.0", "N", 90) == NOWHERE && degrees("5260.0", "N", 90) == NOWHERE);
	assert(degrees("", "N", 90) == NOWHERE && degrees("-100", "N", 90) == NOWHERE);

	/* the position is lost */
	assert(say(&g, "GNGGA,120001.00,,,,,0,00,99.99,,,,,,") && !g.fix);
	assert(strstr(screen(&g, 0), "Latitude    -\n"));

	/* times */
	assert(when("000000", "290228") == 1835395200 && when("235959", "311227") == 1830297599);
	assert(!when("", "") && !when("063350", "") && !when("246000", "141226") && !when("0633x0", "141226"));
	assert(!when("000000", "010120"));

	assert(fixed("12.345", 2) == 1234 && fixed("-1.5", 3) == -1500 && fixed("", 2) == 0);
	assert(fixed("99999999999", 0) == 0 && fixed("7", 0) == 7 && fixed("1.2.3", 1) == 12);

	/* noise with a right checksum */
	wide = 1;
	for (i = 0; i < 200000; i++) {
		static const char set[] = "GNRMCGASV0123456789,,,,,,.-NSEWx";
		char text[120];
		int len = 6 + rand_r(&seed) % 100;

		strcpy(text, i % 3 == 0 ? "GNRMC," : i % 3 == 1 ? "GNGGA," : "GPGSV,");
		for (j = 6; j < (unsigned int)len; j++)
			text[j] = set[rand_r(&seed) % (sizeof(set) - 1)];
		text[len] = 0;
		say(&g, text);
		if (i % 16 == 0)
			screen(&g, 0);
	}

	freopen("/dev/null", "w", stderr);
	assert(gps_main(2, (char *[]){ "gps", "x", NULL }) == 2);
	assert(gps_main(3, (char *[]){ "gps", "position", "0", NULL }) == 2);
	assert(gps_main(3, (char *[]){ "gps", "raw", "1", NULL }) == 2);
	puts("PASS: gps");
	return 0;
}
