// SPDX-License-Identifier: GPL-3.0-or-later
#define main tmenu_main
#include "tmenu.c"
#undef main
#undef NDEBUG
#include <assert.h>

/* Runs the output through a small terminal and looks where it lands. */
static char screen[23][COLS + 1];

static void show(const char *s)
{
	int row = 0, col = 0, n;

	while (*s) {
		if (*s == '\033') {
			if (sscanf(s, "\033[%d;%dH%n", &row, &col, &n) == 2 &&
			    s[n - 1] == 'H') {
				row--, col--;
				s += n;
				continue;
			}
			s += strcspn(s, "mHJhl") + 1;
			continue;
		}
		assert(row < 23 && col < COLS);
		screen[row][col++] = *s++;
	}
}

static void check_layout(int count)
{
	char out[320];
	int i, x, y, n, hits[MAX_TILES] = { 0 };

	tile_count = count;
	memset(screen, '.', sizeof(screen));
	for (i = 0; i < count; i++) {
		snprintf(tiles[i].name, sizeof(tiles[i].name), "%c%s", 'A' + i,
			 "bcdefghijklmnopqrst");
		strcpy(tiles[i].value, "fifteen letters");
		n = format_tile(out, sizeof(out), i);
		assert(n > 0 && n < (int)sizeof(out));
		show(out);
	}
	/* a finger on the name of a tile hits this tile */
	for (y = 0; y < 23; y++)
		for (x = 0; x < COLS; x++)
			if (isupper((unsigned char)screen[y][x])) {
				i = tile_at(x * FONT_W, y * FONT_H + STATUS_LINE,
					    count);
				assert(i == screen[y][x] - 'A');
				hits[i]++;
			}
	for (i = 0; i < count; i++)
		assert(hits[i] == 1);
	/* every tile can be reached by rolling, and nothing else */
	for (i = 0; i < count; i++) {
		for (n = 0; n < 4; n++)
			assert(tile_next(i, "ABCD"[n], count) < count &&
			       tile_next(i, "ABCD"[n], count) >= 0);
		assert(i == count - 1 || tile_next(i, 'C', count) == i + 1);
	}
	for (y = 0; y < 240; y++)
		for (x = 0; x < 320; x++)
			assert(tile_at(x, y, count) < count);
}

static void check_values(int setting, const int *want)
{
	int now = *want++;

	while (*want >= 0) {
		now = next_value(setting, now);
		assert(now == *want++);
	}
}

static int program(const char *text, struct program *p)
{
	char line[160];

	snprintf(line, sizeof(line), "%s", text);
	return parse_program(line, p);
}

int main(void)
{
	struct program p;
	int i;

	for (i = 1; i <= MAX_TILES; i++)
		check_layout(i);
	assert(tile_next(5, 'B', 7) == 6 && tile_next(4, 'B', 7) == 6);
	assert(tile_next(6, 'B', 7) == 6 && tile_next(6, 'A', 7) == 4);
	assert(tile_next(5, 'B', 6) == 5 && tile_next(0, 'A', 7) == 0);
	assert(tile_at(10, 5, 7) == -1 && tile_at(10, 25, 7) == -1);
	assert(tile_at(319, 200, 7) == 6);

	check_values(S_TIMEOUT, (int[]){ 3, 5, 10, 0, 1, 3, -1 });
	check_values(S_TIMEOUT, (int[]){ 60, 0, -1 });
	check_values(S_BRIGHTNESS, (int[]){ 16, 4, 8, 12, 16, -1 });
	check_values(S_BRIGHTNESS, (int[]){ 5, 8, -1 });
	check_values(S_KEYS, (int[]){ 0, 40, 255, 0, -1 });
	check_values(S_KEYS, (int[]){ 120, 255, -1 });
	check_values(S_BEEP, (int[]){ 0, 4, 8, 0, -1 });
	check_values(S_BEEP, (int[]){ 6, 8, -1 });

	page = MAIN;
	make_tiles();
	assert(tile_count == T_CLOSE + 1 && tile_count <= MAX_TILES);
	assert(!strcmp(tiles[T_CLOSE].name, "Close") &&
	       !strcmp(tiles[T_POWER].name, "Power off") &&
	       !strcmp(tiles[T_BEEP].name, "Beep"));

	assert(program("Top=top\n", &p) && !strcmp(p.name, "Top") &&
	       !strcmp(p.command, "top"));
	assert(program("  A b = env X=1 c  \n", &p) && !strcmp(p.name, "A b") &&
	       !strcmp(p.command, "env X=1 c"));
	assert(!program("# Top=top\n", &p) && !program("\n", &p) &&
	       !program("Top\n", &p) && !program("Top=\n", &p) &&
	       !program("=top\n", &p));

	assert(is_login_session("61 (bash) S 1 61 61 1025 70 4194560 1"));
	assert(is_login_session("61 (a) b) S 1 61 61 1025 70 4194560 1"));
	assert(!is_login_session("61 (getty) S 1 61 61 1025 61 4194560 1"));
	assert(!is_login_session("61 (login) S 1 61 61 1025 61 4194560 1"));
	assert(!is_login_session("70 (vi) S 61 70 61 1025 70 4194560 1"));
	assert(!is_login_session("62 (sh) S 1 62 62 1027 62 4194560 1"));
	puts("PASS: tmenu");
	return 0;
}
