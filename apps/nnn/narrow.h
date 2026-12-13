/* nnn on the narrow ncurses of the image: one byte is one character */
#include <wchar.h>
static inline int narrow_get_wch(wint_t *c) {
	int k = getch();
	if (k == ERR) return ERR;
	*c = k;
	return k > 255 ? KEY_CODE_YES : OK;
}
static inline int narrow_mvaddnwstr(int y, int x, const wchar_t *s, int n) {
	if (move(y, x) == ERR) return ERR;
	for (; *s && n != 0; ++s, --n) addch(*s < 256 ? (unsigned char)*s : '?');
	return OK;
}
#define get_wch narrow_get_wch
#define unget_wch ungetch
#define mvaddnwstr narrow_mvaddnwstr
