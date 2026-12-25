/* web: a small text browser for the T-Deck. See docs/design/specs/2026-12-25-web-design.md */
#define _GNU_SOURCE
#include <curl/curl.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __XTENSA__
#include <mbedtls/pem.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#endif

/* No "static const" tables of numbers here: with FDPIC the compiler gets their
   address wrong if they hold no pointers, and they read as zeros. */

#define BLOCK 16384	/* memory comes in pieces of this size */
#define BLOCKS 56
#define PARA 3000	/* bytes of one paragraph */
#define CELLS 4080	/* characters of one paragraph on the display, 6 bytes each */
#define URL_MAX 2048
#define INPUT 1024
#define HISTORY 30
#define ROWS 100
#define COLS 250
#define AGENT "web/0.1.0 (T-Linux; text browser)"
#define SEARCH "https://lite.duckduckgo.com/lite/?q="

enum { LINK, FIELD, SECRET, CHECK, RADIO, CHOICE, SUBMIT };
enum { S_HEAD = 1, S_TOP = 2, S_PRE = 4, S_RULE = 8 };
enum { M_LINK = 1, M_END, M_AGAIN, M_BOLD, M_PLAIN };	/* marks in the text */

struct pair { struct pair *next; char *name, *value; };
struct form { char *action; int post; struct pair *hidden, **last; };
struct item {
	unsigned char kind, on;
	struct form *form;
	char *name, *value;	/* the address of a link is in value */
	struct pair *options;
	char *edited;		/* from malloc */
};
struct para { uint16_t len, before; unsigned char style, indent, hang, gap; };
struct pos { int block, at, row; };
struct anchor { uint32_t hash; int para; };

static struct termios saved_tio;
static int raw_mode, rows = 23, cols = 53;
static volatile sig_atomic_t resized = 1, quit;
static void message(const char *format, ...) __attribute__((format(printf, 1, 2)));

static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---- text ---- */

/* One character of UTF-8; returns its bytes, or 0 if it is damaged. */
static int decode(const char *s, unsigned *cp)
{
	const unsigned char *p = (const unsigned char *)s;
	int n = *p < 0x80 ? 1 : (*p & 0xe0) == 0xc0 ? 2 : (*p & 0xf0) == 0xe0 ? 3 : (*p & 0xf8) == 0xf0 ? 4 : 0;
	if (!n)
		return 0;
	*cp = n == 1 ? *p : *p & (0x7f >> n);
	for (int i = 1; i < n; i++) {
		if ((p[i] & 0xc0) != 0x80)
			return 0;
		*cp = *cp << 6 | (p[i] & 0x3f);
	}
	unsigned least = n == 1 ? 0 : n == 2 ? 0x80 : n == 3 ? 0x800 : 0x10000;
	return *cp < least || *cp > 0x10ffff || (*cp >= 0xd800 && *cp < 0xe000) ? 0 : n;
}

static int encode(char *to, unsigned c)
{
	if (c < 0x80) {
		to[0] = c;
		return 1;
	}
	int n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
	for (int i = n - 1; i > 0; i--, c >>= 6)
		to[i] = 0x80 | (c & 0x3f);
	to[0] = (n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | c;
	return n;
}

static int width(unsigned c)
{
	if ((c >= 0x300 && c < 0x370) || (c >= 0xfe00 && c < 0xfe10) || c == 0x200d)
		return 0;
	return (c >= 0x1100 && c < 0x1160) || (c >= 0x2e80 && c < 0xa4d0) || (c >= 0xac00 && c < 0xd7a4)
		|| (c >= 0xf900 && c < 0xfb00) || (c >= 0xfe30 && c < 0xfe70) || (c >= 0xff00 && c < 0xff61)
		|| (c >= 0x1f300 && c < 0x1f650) || (c >= 0x1f900 && c < 0x1fa00) || (c >= 0x20000 && c < 0x40000) ? 2 : 1;
}

/* What may go to the terminal. Everything from outside passes here. */
static int harmless(unsigned c)
{
	return c >= 0x20 && !(c >= 0x7f && c < 0xa0) && c != 0xad && c != 0x61c && !(c >= 0x200b && c < 0x2010)
		&& !(c >= 0x2028 && c < 0x202f) && !(c >= 0x2060 && c < 0x2070) && c != 0xfeff
		&& !(c >= 0xe0000 && c < 0xe1000);
}

/* The console has 256 characters; what it lacks and is common gets a stand-in. */
static const char *stand_in(unsigned c)
{
	switch (c) {
	case 0xa0: case 0x2002: case 0x2003: case 0x2007: case 0x2009: case 0x200a: case 0x202f: case 0x3000: return " ";
	case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: return "-";
	case 0x2018: case 0x2019: case 0x201a: case 0x2032: case 0x2039: case 0x203a: return "'";
	case 0x201c: case 0x201d: case 0x201e: case 0x2033: return "\"";
	case 0x2026: return "...";
	case 0x2022: case 0x25cf: case 0x25aa: return "*";
	case 0x20ac: return "EUR";
	case 0x2122: return "(TM)";
	case 0xa9: return "(c)";
	case 0xae: return "(R)";
	case 0x2190: return "<-";
	case 0x2192: return "->";
	case 0xd7: return "x";
	}
	return NULL;
}

/* A byte that is not UTF-8 is most likely Windows-1252. */
static unsigned from_1252(unsigned c)
{
	static const char *const high = "\u20ac?\u201a\u0192\u201e\u2026\u2020\u2021\u02c6\u2030\u0160\u2039\u0152?\u017d?"
		"?\u2018\u2019\u201c\u201d\u2022\u2013\u2014\u02dc\u2122\u0161\u203a\u0153?\u017e\u0178";
	const char *p = high;
	unsigned cp = c;
	if (c < 0x80 || c > 0x9f)
		return c;
	for (unsigned i = 0x80; i <= c; i++)
		p += decode(p, &cp);
	return cp;
}

/* What &name; stands for, 0 if it is unknown. */
static unsigned entity(const char *s, int n)
{
	static const char *const latin = "nbsp iexcl cent pound curren yen brvbar sect uml copy ordf laquo not shy reg macr "
		"deg plusmn sup2 sup3 acute micro para middot cedil sup1 ordm raquo frac14 frac12 frac34 iquest "
		"Agrave Aacute Acirc Atilde Auml Aring AElig Ccedil Egrave Eacute Ecirc Euml Igrave Iacute Icirc Iuml "
		"ETH Ntilde Ograve Oacute Ocirc Otilde Ouml times Oslash Ugrave Uacute Ucirc Uuml Yacute THORN szlig "
		"agrave aacute acirc atilde auml aring aelig ccedil egrave eacute ecirc euml igrave iacute icirc iuml "
		"eth ntilde ograve oacute ocirc otilde ouml divide oslash ugrave uacute ucirc uuml yacute thorn yuml ";
	static const char *const others = "amp & lt < gt > quot \" apos ' ndash - mdash - hellip \u2026 lsquo ' rsquo ' ldquo \" rdquo \" "
		"sbquo ' bdquo \" lsaquo < rsaquo > bull * euro \u20ac trade \u2122 larr \u2190 rarr \u2192 uarr \u2191 darr \u2193 "
		"minus - le \u2264 ge \u2265 ne \u2260 infin \u221e asymp \u2248 radic \u221a sum \u2211 pi \u03c0 alpha \u03b1 beta \u03b2 "
		"gamma \u03b3 delta \u03b4 epsilon \u03b5 lambda \u03bb mu \u03bc sigma \u03c3 omega \u03c9 Omega \u03a9 Delta \u0394 "
		"ensp \u2002 emsp \u2003 thinsp \u2009 zwnj \u200c zwj \u200d lrm \u200e rlm \u200f prime ' Prime \" middot \u00b7 "
		"check \u2713 star \u2606 hearts \u2665 times \u00d7 lbrack [ rbrack ] lpar ( rpar ) colon : comma , period . "
		"NewLine   Tab   sol / num # excl ! dollar $ percnt % plus + equals = quest ? commat @ lowbar _ ";
	unsigned c = 0;

	if (*s == '#') {
		int hex = n > 1 && (s[1] | 32) == 'x';
		for (int i = 1 + hex; i < n; i++) {
			int d = s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : hex && (s[i] | 32) >= 'a' && (s[i] | 32) <= 'f' ? (s[i] | 32) - 'a' + 10 : -1;
			if (d < 0 || (c = c * (hex ? 16 : 10) + d) > 0x10ffff)
				return 0;
		}
		return c >= 0xd800 && c < 0xe000 ? 0 : from_1252(c);
	}
	c = 160;
	for (const char *p = latin; *p; p = strchr(p, ' ') + 1, c++)
		if (!strncmp(p, s, n) && p[n] == ' ')
			return c;
	for (const char *p = others; *p;) {
		const char *value = strchr(p, ' ') + 1;
		if (value - p == n + 1 && !strncmp(p, s, n)) {
			decode(value, &c);
			return c;
		}
		p = value + decode(value, &c);
		if (*p == ' ')
			p++;
	}
	return 0;
}

/* Replaces the entities in a value; the text only gets shorter. */
static void entities(char *s)
{
	char *to = s;
	while (*s) {
		int n = 1;
		if (*s == '&') {
			while (n < 12 && ((s[n] >= '0' && s[n] <= '9') || ((s[n] | 32) >= 'a' && (s[n] | 32) <= 'z') || (n == 1 && s[n] == '#')))
				n++;
			unsigned c = n > 1 ? entity(s + 1, n - 1) : 0;
			/* "&copy=1" in an address is no entity */
			if (c && (s[n] == ';' || s[n] != '=')) {
				char utf[4];
				int len = encode(utf, c);
				if (len <= n + (s[n] == ';')) {
					s += n + (s[n] == ';');
					memcpy(to, utf, len);
					to += len;
					continue;
				}
			}
		}
		*to++ = *s++;
	}
	*to = 0;
}

static void copy(char *to, const char *from, int size)
{
	snprintf(to, size, "%s", from);
}

/* Is this word in the list? */
static int in(const char *word, const char *list)
{
	int n = strlen(word);
	for (const char *p = list; n && (p = strstr(p, word)); p += n)
		if ((p == list || p[-1] == ' ') && (p[n] == ' ' || !p[n]))
			return 1;
	return 0;
}

/* ---- the page in memory ---- */

static void *blocks[BLOCKS];
static int n_blocks, full;
static char *room;
static int room_left;

static struct { char *mem; int used, last; } text[BLOCKS];	/* last: where its last paragraph starts */
static int n_text, n_para, text_bytes;
static struct item *item_mem[BLOCKS];
static int n_items;
static struct anchor *anchor_mem[BLOCKS];
static int n_anchors;
#define ITEMS ((int)(BLOCK / sizeof(struct item)))
#define ANCHORS ((int)(BLOCK / sizeof(struct anchor)))

static char title[200], page_url[URL_MAX] = "about:start", base[URL_MAX];
static int page_status, page_post;

/* Not malloc: its header would make this need a free block of 32 KB. */
static void *block(void)
{
	void *p = full || n_blocks == BLOCKS ? MAP_FAILED
		: mmap(NULL, BLOCK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED) {
		full = 1;
		return NULL;
	}
	return blocks[n_blocks++] = p;
}

static void *get(int n)
{
	n = (n + sizeof(void *) - 1) & -(int)sizeof(void *);
	if (n > room_left) {
		char *p = block();
		if (!p)
			return NULL;
		room = p;
		room_left = BLOCK;
	}
	room += n;
	room_left -= n;
	return room - n;
}

static char *keep(const char *s)
{
	int n = strlen(s) + 1;
	if (n == 1)
		return "";
	char *p = get(n);
	return p ? memcpy(p, s, n) : NULL;
}

static struct item *item(int i)
{
	return &item_mem[i / ITEMS][i % ITEMS];
}

/* Returns -1 if there is no room. */
static int new_item(int kind, struct form *form, char *name, char *value)
{
	if (!name || !value || (n_items % ITEMS == 0 && !(item_mem[n_items / ITEMS] = block())))
		return -1;
	*item(n_items) = (struct item){ .kind = kind, .form = form, .name = name, .value = value };
	return n_items++;
}

static struct para *at(struct pos p)
{
	return (struct para *)(text[p.block].mem + p.at);
}

static int size_of(struct para *p)
{
	return (sizeof *p + p->len + 3) & ~3;
}

static int next(struct pos *p)
{
	int after = p->at + size_of(at(*p));
	if (after < text[p->block].used)
		p->at = after;
	else if (p->block + 1 < n_text && text[p->block + 1].used)
		p->block++, p->at = 0;
	else
		return 0;
	p->row = 0;
	return 1;
}

static int previous(struct pos *p)
{
	if (p->at)
		p->at -= at(*p)->before;
	else if (p->block)
		p->block--, p->at = text[p->block].last;
	else
		return 0;
	p->row = 0;
	return 1;
}

static void store(const char *s, int len, int style, int indent, int hang, int gap)
{
	struct para head = { len, 0, style, indent, hang, gap };
	int size = size_of(&head);
	if (!n_text || text[n_text - 1].used + size > BLOCK) {
		char *mem = block();
		if (!mem)
			return;
		text[n_text].mem = mem;
		text[n_text].used = text[n_text].last = 0;
		n_text++;
	}
	int i = n_text - 1;
	if (text[i].used)
		head.before = text[i].used - text[i].last;
	memcpy(text[i].mem + text[i].used, &head, sizeof head);
	memcpy(text[i].mem + text[i].used + sizeof head, s, len);
	text[i].last = text[i].used;
	text[i].used += size;
	text_bytes += size;
	n_para++;
}

/* ---- HTML ---- */

enum { TEXT, OPEN, NAME, SPACE, ATTR, AFTER, EQUALS, VALUE, BANG, COMMENT, RAW };
static const char *const known = "href src alt name value type action method content http-equiv checked selected "
	"hidden id title aria-label style start aria-hidden ";
#define KNOWN 19

static struct {
	int state, quote, dashes, closing, empty;
	char tag[16], attr[16];
	int tag_len, attr_len, which;
	char values[4096];
	int used, value[KNOWN];		/* where its value starts + 1 */
	char skip[16];			/* the element that is left out */
	int skip_depth;
	char raw[12], capture[1200];
	int raw_len, captured, matched, in_title, in_area;
	char ent[14];
	int ent_len;
	char utf[5];
	int utf_len, utf_need;

	char para[PARA];
	int len, any, blank, gap, column;
	char bullet[12];
	int hang, list[16], depth, quotes, head, pre, bold, bold_put, cell, in_row, broken;
	int link, link_item, link_again, link_picture;	/* link: 1 waits for text, 2 is in the text */
	int link_kind;
	char *link_name, *link_value;
	char link_label[120];
	struct form *form;
	int choice;			/* number of the item + 1 */
	char option[120], option_value[200];
	int option_len, option_open, option_on, option_has_value;
	int plain, got_title;
} h;

static void flush_para(void)
{
	while (h.len > h.hang && h.para[h.len - 1] == ' ')
		h.len--;
	if (h.any) {
		int indent = 2 * (h.depth + h.quotes);
		if (h.hang && indent)
			indent += h.hang - 2;
		if (h.link == 2 && !h.link_again && h.len < PARA)
			h.para[h.len++] = M_END;
		store(h.para, h.len, (h.head ? S_HEAD : 0) | (h.head == 1 ? S_TOP : 0) | (h.pre ? S_PRE : 0),
		      indent > h.hang ? indent > 40 ? 40 : indent : h.hang, h.hang, h.gap && n_para);
		h.gap = 0;
	}
	h.len = h.any = h.broken = h.blank = h.hang = h.cell = h.bold_put = h.column = 0;
	h.link_again = h.link == 2;
}

static void put_mark(int mark, int number)
{
	h.para[h.len++] = mark;
	for (int i = 12; i >= 0; i -= 6)
		h.para[h.len++] = 0x80 | (number >> i & 0x3f);
}

/* Something that can be seen follows. */
static void before_text(void)
{
	if (h.broken)
		flush_para();
	if (!h.any) {
		h.any = 1;
		h.len = h.hang = strlen(h.bullet);
		memcpy(h.para, h.bullet, h.len);
		*h.bullet = 0;
	} else if (h.cell || h.blank) {
		if (h.cell)
			h.para[h.len++] = ' ';
		h.para[h.len++] = ' ';
	}
	h.blank = h.cell = 0;
	if (h.link == 1) {
		h.link_item = new_item(h.link_kind, h.form, h.link_name, h.link_value);
		h.link = h.link_item < 0 ? 0 : 2;
		h.link_again = 0;
		if (h.link)
			put_mark(M_LINK, h.link_item);
	} else if (h.link == 2 && h.link_again) {
		put_mark(M_AGAIN, h.link_item);
		h.link_again = 0;
	}
	if (!!h.bold != h.bold_put) {
		h.bold_put = !!h.bold;
		h.para[h.len++] = h.bold ? M_BOLD : M_PLAIN;
	}
}

static void letter(unsigned c)
{
	const char *instead = stand_in(c);
	int blank = c == ' ' || c == 0xa0 || c == '\n' || c == '\t' || c == '\r' || c == '\f';

	if (h.skip_depth)
		return;
	if (h.choice) {
		if (h.option_open && (blank || harmless(c)) && h.option_len < (int)sizeof h.option - 5
		    && !(blank && (!h.option_len || h.option[h.option_len - 1] == ' ')))
			h.option_len += encode(h.option + h.option_len, blank ? ' ' : c);
		return;
	}
	if (h.pre && blank) {
		if (c == '\r')
			return;
		if (c == '\n') {
			if (!h.any)
				h.gap = 1;
			flush_para();
			return;
		}
		int n = c == '\t' ? 8 - h.column % 8 : 1;
		if (h.len > PARA - 40)
			flush_para();
		h.blank = 0;
		before_text();
		for (h.column += n; n; n--)
			h.para[h.len++] = ' ';
		return;
	}
	if (blank) {
		h.blank = 1;
		/* long enough: go on in the next one */
		if (h.len > PARA - 400) {
			flush_para();
		}
		return;
	}
	if (!harmless(c))
		return;
	if (h.len > PARA - 40)
		flush_para();
	before_text();
	if (instead) {
		int n = strlen(instead);
		memcpy(h.para + h.len, instead, n);
		h.len += n;
	} else
		h.len += encode(h.para + h.len, c);
	h.column++;
}

static void words(const char *s)
{
	while (*s) {
		unsigned c;
		int n = decode(s, &c);
		if (!n)
			n = 1, c = from_1252((unsigned char)*s);
		letter(c);
		s += n;
	}
}

static void end_link(void)
{
	if (h.link == 1 && (*h.link_label || h.link_picture))
		words(*h.link_label ? h.link_label : "[picture]");
	if (h.link == 2 && !h.link_again)
		h.para[h.len++] = M_END;
	h.link = h.link_again = 0;
}

static void start_link(int kind, char *name, char *value, const char *label)
{
	end_link();
	h.link_picture = 0;
	if (!name || !value)
		return;
	h.link = 1;
	h.link_kind = kind;
	h.link_name = name;
	h.link_value = value;
	copy(h.link_label, label ? label : "", sizeof h.link_label);
}

static int put_field(int kind, char *name, char *value)
{
	end_link();
	if (!h.form)		/* only JavaScript could use it */
		return -1;
	if (h.len > PARA - 40)
		flush_para();
	int i = new_item(kind, h.form, name, value);
	if (i < 0)
		return -1;
	before_text();
	put_mark(M_LINK, i);
	h.para[h.len++] = M_END;
	return i;
}

static const char *value(const char *name)
{
	int i = 0;
	for (const char *p = known; *p; p = strchr(p, ' ') + 1, i++)
		if (!strncmp(p, name, strlen(name)) && p[strlen(name)] == ' ')
			return h.value[i] ? h.values + h.value[i] - 1 : NULL;
	return NULL;
}

static const char *value_or(const char *name, const char *other)
{
	const char *v = value(name);
	return v ? v : other;
}

static uint32_t hash(const char *s)
{
	uint32_t x = 2166136261u;
	while (*s)
		x = (x ^ (unsigned char)*s++) * 16777619u;
	return x;
}

static void anchor(const char *s)
{
	if (!s || !*s || (n_anchors % ANCHORS == 0 && !(anchor_mem[n_anchors / ANCHORS] = block())))
		return;
	/* the paragraph that is being written, or the next one */
	anchor_mem[n_anchors / ANCHORS][n_anchors % ANCHORS] = (struct anchor){ hash(s), n_para };
	n_anchors++;
}

static void end_option(void)
{
	if (!h.choice || !h.option_open)
		return;
	h.option_open = 0;
	while (h.option_len && h.option[h.option_len - 1] == ' ')
		h.option_len--;
	h.option[h.option_len] = 0;
	struct item *it = item(h.choice - 1);
	struct pair *o = get(sizeof *o), **end = &it->options;
	if (!o)
		return;
	o->next = NULL;
	o->name = keep(h.option);
	o->value = h.option_has_value ? keep(h.option_value) : o->name;
	if (!o->name || !o->value)
		return;
	while (*end)
		end = &(*end)->next;
	*end = o;
	if (h.option_on || o == it->options)
		it->value = o->name;
}

static void line_break(int gap)
{
	flush_para();
	h.gap |= gap && !h.depth;	/* lists stay close together */
}

/* In a row of a table only if more text follows in the same cell. */
static void soft_break(void)
{
	if (h.in_row)
		h.broken = h.any && !h.cell;
	else
		line_break(0);
}

static void refresh(const char *s)
{
	const char *p = strcasestr(s, "url=");
	if (!p)
		return;
	p += 4;
	char to[URL_MAX];
	copy(to, p + (*p == '\'' || *p == '"'), sizeof to);
	to[strcspn(to, "'\"")] = 0;
	line_break(1);
	start_link(LINK, "", keep(to), NULL);
	words("This page goes on here");
	end_link();
	line_break(1);
}

static void input_field(void)
{
	const char *type = value_or("type", "text");
	char *name = keep(value_or("name", ""));
	const char *v = value_or("value", "");
	int i;

	if (!name || !h.form)
		return;
	if (!strcasecmp(type, "hidden")) {
		struct pair *p = get(sizeof *p);
		if (!p || !(p->value = keep(v)))
			return;
		p->next = NULL;
		p->name = name;
		*h.form->last = p;
		h.form->last = &p->next;
	} else if (!strcasecmp(type, "submit") || !strcasecmp(type, "image")) {
		int picture = (type[0] | 32) == 'i';
		start_link(SUBMIT, name, keep(v), NULL);
		words(*v ? v : picture ? value_or("alt", "Send") : "Send");
		end_link();
		h.blank = 1;
	} else if (!strcasecmp(type, "checkbox") || !strcasecmp(type, "radio")) {
		if (!*name)
			return;
		i = put_field((type[0] | 32) == 'c' ? CHECK : RADIO, name, keep(value_or("value", "on")));
		if (i >= 0)
			item(i)->on = value("checked") != NULL;
		h.blank = 1;
	} else if (!in(type, "button reset file range color")) {
		put_field(strcasecmp(type, "password") ? FIELD : SECRET, name, keep(v));
		h.blank = 1;
	}
}

static void start_tag(void)
{
	const char *t = h.tag;

	if (h.skip_depth) {
		if (!strcmp(t, h.skip) && !h.empty)
			h.skip_depth++;
		return;
	}
	if (in(t, "script style title textarea iframe noembed noframes xmp")) {
		h.in_title = !strcmp(t, "title") && !h.got_title;
		h.in_area = 0;
		if (!strcmp(t, "textarea"))
			h.in_area = put_field(FIELD, keep(value_or("name", "")), "") + 1;
		if (!strcmp(t, "iframe") && value("src") && *value("src")) {
			line_break(0);
			start_link(LINK, "", keep(value("src")), NULL);
			words("[frame]");
			end_link();
			line_break(0);
		}
		copy(h.raw, t, sizeof h.raw);
		h.captured = h.matched = h.raw_len = 0;
		h.state = RAW;
		return;
	}
	const char *style = value_or("style", "");
	if ((in(t, "svg template video audio canvas object math datalist") && !h.empty)
	    || (in(t, "div span section nav ul ol dialog aside header footer form table a button")
		&& (value("hidden") || strstr(style, "display:none") || strstr(style, "display: none")))) {
		copy(h.skip, t, sizeof h.skip);
		h.skip_depth = 1;
		return;
	}
	if (value("id"))
		anchor(value("id"));
	if (h.choice && !in(t, "option optgroup"))
		return;

	if (!strcmp(t, "a")) {
		const char *to = value("href");
		if (value("name"))
			anchor(value("name"));
		end_link();
		if (to) {
			while (*to == ' ' || *to == '\n' || *to == '\t')
				to++;
			if (strncasecmp(to, "javascript:", 11) && strcmp(to, "#") && *to)
				start_link(LINK, "", keep(to), value_or("aria-label", value("title")));
		}
	} else if (!strcmp(t, "br")) {
		if (h.pre || h.any)
			flush_para();
		else
			h.gap = 1;
	} else if (in(t, "p blockquote dl figure table fieldset ul ol pre form h1 h2 h3 h4 h5 h6 hr")) {
		line_break(!(in(t, "ul ol") && h.depth) && strcmp(t, "form") && strcmp(t, "table"));
		if (*t == 'h' && t[1] == 'r') {
			store("-", 1, S_RULE, 0, 0, 0);
			h.gap = 0;
		} else if (*t == 'h')
			h.head = t[1] <= '2' ? 1 : 2;
		else if (!strcmp(t, "pre"))
			h.pre = 1;
		else if (!strcmp(t, "blockquote"))
			h.quotes += h.quotes < 10;
		else if (!strcmp(t, "ul") || !strcmp(t, "ol")) {
			if (h.depth < 15)
				h.depth++;
			h.list[h.depth] = *t == 'o' ? atoi(value_or("start", "1")) : -1;
		} else if (!strcmp(t, "form")) {
			struct form *f = get(sizeof *f);
			if (f) {
				*f = (struct form){ .action = keep(value_or("action", "")) };
				f->last = &f->hidden;
				f->post = !strcasecmp(value_or("method", ""), "post");
				if (f->action)
					h.form = f;
			}
		}
	} else if (!strcmp(t, "li")) {
		line_break(0);
		int *n = &h.list[h.depth];
		if (h.depth && *n >= 0)
			snprintf(h.bullet, sizeof h.bullet, "%d. ", (*n)++ % 100000);
		else
			strcpy(h.bullet, "* ");
	} else if (in(t, "div section article main header footer nav aside address center")) {
		soft_break();
	} else if (in(t, "figcaption tr caption legend details summary dt dd body thead tbody tfoot hgroup search dialog menu")) {
		line_break(0);
		h.in_row = !strcmp(t, "tr");
		if (!strcmp(t, "dd"))
			strcpy(h.bullet, "  ");
		if (!strcmp(t, "dt"))
			h.bold = 1;
	} else if (!strcmp(t, "td") || !strcmp(t, "th")) {
		end_link();
		h.cell = h.any;
		h.broken = 0;
		h.bold = t[1] == 'h';
	} else if (!strcmp(t, "b") || !strcmp(t, "strong"))
		h.bold++;
	else if (!strcmp(t, "img")) {
		const char *alt = value_or("alt", "");
		if (*alt && !h.link)
			letter('[');
		words(alt);
		if (*alt && !h.link)
			letter(']');
		h.link_picture = 1;
	} else if (!strcmp(t, "input"))
		input_field();
	else if (!strcmp(t, "button")) {
		if (!in(value_or("type", "submit"), "button reset") && h.form)
			start_link(SUBMIT, keep(value_or("name", "")), keep(value_or("value", "")), value_or("aria-label", value_or("title", "Send")));
	} else if (!strcmp(t, "select")) {
		h.choice = put_field(CHOICE, keep(value_or("name", "")), "") + 1;
		h.option_open = 0;
		if (!h.choice) {
			strcpy(h.skip, "select");
			h.skip_depth = 1;
		}
	} else if (!strcmp(t, "option")) {
		end_option();
		h.option_open = 1;
		h.option_len = 0;
		h.option_on = value("selected") != NULL;
		h.option_has_value = value("value") != NULL;
		copy(h.option_value, value_or("value", ""), sizeof h.option_value);
	} else if (!strcmp(t, "base") && value("href")) {
		if (!strncasecmp(value("href"), "http://", 7) || !strncasecmp(value("href"), "https://", 8))
			copy(base, value("href"), sizeof base);
	} else if (!strcmp(t, "meta")) {
		if (!strcasecmp(value_or("http-equiv", ""), "refresh"))
			refresh(value_or("content", ""));
	} else if (!strcmp(t, "frame") && value("src")) {
		start_link(LINK, "", keep(value("src")), NULL);
		words("[frame]");
		end_link();
		line_break(0);
	}
}

static void end_tag(void)
{
	const char *t = h.tag;

	if (h.skip_depth) {
		if (!strcmp(t, h.skip))
			h.skip_depth--;
		return;
	}
	if (h.choice) {
		if (!strcmp(t, "option") || !strcmp(t, "select"))
			end_option();
		if (!strcmp(t, "select")) {
			h.choice = 0;
			h.blank = 1;
		}
		return;
	}
	if (!strcmp(t, "a"))
		end_link();
	else if (!strcmp(t, "button")) {
		if (h.link && h.link_kind == SUBMIT)
			end_link();
		h.blank = 1;
	} else if (!strcmp(t, "b") || !strcmp(t, "strong"))
		h.bold -= h.bold > 0;
	else if (!strcmp(t, "td") || !strcmp(t, "th"))
		h.bold = 0;
	else if (!strcmp(t, "ul") || !strcmp(t, "ol")) {
		flush_para();
		h.depth -= h.depth > 0;
		line_break(1);
		*h.bullet = 0;
	} else if (!strcmp(t, "li")) {
		line_break(0);
		*h.bullet = 0;
	} else if (in(t, "p blockquote dl figure table fieldset pre form h1 h2 h3 h4 h5 h6")) {
		line_break(strcmp(t, "form") && strcmp(t, "table"));
		if (*t == 'h')
			h.head = 0;
		else if (!strcmp(t, "pre"))
			h.pre = 0;
		else if (!strcmp(t, "blockquote"))
			h.quotes -= h.quotes > 0;
		else if (!strcmp(t, "form"))
			h.form = NULL;
		else if (!strcmp(t, "table"))
			h.bold = h.in_row = 0;
	} else if (in(t, "div section article main header footer nav aside address center")) {
		soft_break();
	} else if (in(t, "figcaption tr caption legend details summary dt dd hgroup search dialog menu")) {
		line_break(0);
		h.in_row &= strcmp(t, "tr") != 0;
		if (!strcmp(t, "dt"))
			h.bold = 0;
		if (!strcmp(t, "dd"))
			*h.bullet = 0;
	}
}

static void end_of_tag(void)
{
	h.state = TEXT;
	h.values[h.used < (int)sizeof h.values ? h.used : (int)sizeof h.values - 1] = 0;
	for (int i = 0; i < KNOWN; i++)
		if (h.value[i])
			entities(h.values + h.value[i] - 1);
	if (h.closing)
		end_tag();
	else
		start_tag();
}

static void utf_bytes(void)
{
	for (int i = 0; i < h.utf_len; i++)
		letter(from_1252((unsigned char)h.utf[i]));
	h.utf_len = h.utf_need = 0;
}

static void text_byte(int c)
{
	if (c >= 0x80) {
		if (c >= 0xc0 || !h.utf_need) {
			utf_bytes();
			h.utf_need = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
		}
		h.utf[h.utf_len++] = c;
		h.utf[h.utf_len] = 0;
		if (h.utf_len == h.utf_need) {
			unsigned cp;
			if (decode(h.utf, &cp) == h.utf_len) {
				h.utf_len = h.utf_need = 0;
				letter(cp);
			} else
				utf_bytes();
		}
		return;
	}
	if (h.utf_len)
		utf_bytes();
	letter(c);
}

static void end_entity(int c)
{
	int n = h.ent_len - 1;		/* without the & */
	unsigned cp = n ? entity(h.ent + 1, n) : 0;
	int len = h.ent_len;
	h.ent_len = 0;
	if (cp)
		letter(cp);
	else
		for (int i = 0; i < len; i++)
			text_byte((unsigned char)h.ent[i]);
	if (c && !(cp && c == ';'))
		text_byte(c);
}

static void end_raw(void)
{
	h.capture[h.captured] = 0;
	entities(h.capture);
	if (h.in_title) {
		int n = 0;
		for (const char *p = h.capture; *p && n < (int)sizeof title - 1; p++)	/* one blank for many */
			if (!strchr(" \t\r\n", *p))
				title[n++] = *p;
			else if (n && title[n - 1] != ' ')
				title[n++] = ' ';
		title[n] = 0;
		h.got_title = n > 0;
	} else if (h.in_area) {
		char *v = keep(h.capture);
		if (v)
			item(h.in_area - 1)->value = v;
	}
	h.in_title = h.in_area = 0;
}

static void feed(const char *data, int size)
{
	for (int i = 0; i < size && !full; i++) {
		int c = (unsigned char)data[i];
		int white = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
		int low = c >= 'A' && c <= 'Z' ? c + 32 : c;

		if (h.plain) {
			text_byte(c);
			continue;
		}
		switch (h.state) {
		case TEXT:
			if (h.ent_len) {
				if (h.ent_len < 12 && ((low >= 'a' && low <= 'z') || (c >= '0' && c <= '9') || (c == '#' && h.ent_len == 1))) {
					h.ent[h.ent_len++] = c;
					break;
				}
				if (c != '<' && c != '&') {
					end_entity(c);
					break;
				}
				end_entity(0);
			}
			if (c == '<')
				h.state = OPEN;
			else if (c == '&')
				h.ent[h.ent_len++] = '&';
			else
				text_byte(c);
			break;
		case OPEN:
			h.closing = 0;
			h.empty = h.tag_len = h.used = 0;
			memset(h.value, 0, sizeof h.value);
			if (c == '/') {
				h.closing = 1;
				h.state = NAME;
			} else if (c == '!' || c == '?') {
				h.dashes = 0;
				h.state = BANG;
			} else if (low >= 'a' && low <= 'z') {
				h.tag[h.tag_len++] = low;
				h.state = NAME;
			} else {
				h.state = TEXT;
				letter('<');
				i--;
			}
			break;
		case NAME:
			if (c == '>' || c == '/' || white) {
				h.tag[h.tag_len] = 0;
				if (c == '>')
					end_of_tag();
				else {
					h.empty = c == '/';
					h.state = SPACE;
				}
			} else if (h.tag_len < (int)sizeof h.tag - 1)
				h.tag[h.tag_len++] = low;
			break;
		case AFTER:
			if (c == '=') {
				h.state = EQUALS;
				break;
			}
			/* fall through */
		case SPACE:
			if (white)
				break;
			if (c == '>')
				end_of_tag();
			else if (c == '/') {
				h.empty = 1;
				h.state = SPACE;
			} else {
				h.empty = 0;
				h.attr[0] = low;
				h.attr_len = 1;
				h.state = ATTR;
			}
			break;
		case ATTR:
			if (c != '=' && c != '>' && c != '/' && !white) {
				if (h.attr_len < (int)sizeof h.attr - 1)
					h.attr[h.attr_len++] = low;
				break;
			}
			h.attr[h.attr_len] = 0;
			h.which = -1;
			{
				int n = 0;
				for (const char *p = known; *p; p = strchr(p, ' ') + 1, n++)
					if (!strncmp(p, h.attr, h.attr_len) && p[h.attr_len] == ' ' && !h.value[n]
					    && h.used < (int)sizeof h.values - 1) {
						h.which = n;
						h.value[n] = h.used + 1;
						h.values[h.used++] = 0;	/* until there is a value */
					}
			}
			h.state = c == '=' ? EQUALS : AFTER;
			if (c == '>' || c == '/')
				i--;
			break;
		case EQUALS:
			if (white)
				break;
			if (c == '>') {
				end_of_tag();
				break;
			}
			h.quote = c == '"' || c == '\'' ? c : 0;
			if (h.which >= 0)
				h.used--;
			h.state = VALUE;
			if (h.quote)
				break;
			/* fall through */
		case VALUE:
			if (h.quote ? c == h.quote : white || c == '>') {
				if (h.which >= 0) {
					if (h.used >= (int)sizeof h.values - 1)	/* half an address leads nowhere */
						h.used = h.value[h.which] - 1;
					h.values[h.used++] = 0;
				}
				h.state = SPACE;
				if (c == '>')
					end_of_tag();
			} else if (h.which >= 0 && h.used < (int)sizeof h.values - 1 && c)
				h.values[h.used++] = c;
			break;
		case BANG:
			if (c == '-' && ++h.dashes == 2)
				h.state = COMMENT;
			else if (c == '>')
				h.state = TEXT;
			else if (c != '-')
				h.dashes = -1000;
			break;
		case COMMENT:
			if (c == '>' && h.dashes >= 2)
				h.state = TEXT;
			h.dashes = c == '-' ? h.dashes + 1 : 0;
			break;
		case RAW: {
			/* up to </name */
			int n = h.matched;
			int want = n == 0 ? '<' : n == 1 ? '/' : h.raw[n - 2];
			if (want && low == want) {
				h.matched++;
				break;
			}
			if (!want && (white || c == '>' || c == '/')) {
				end_raw();
				copy(h.tag, h.raw, sizeof h.tag);
				h.closing = 1;
				h.matched = 0;
				h.state = SPACE;
				i--;
				break;
			}
			for (int k = 0; k < n && (h.in_title || h.in_area) && h.captured < (int)sizeof h.capture - 2; k++)
				h.capture[h.captured++] = k == 0 ? '<' : k == 1 ? '/' : h.raw[k - 2];
			h.matched = low == '<';
			if (!h.matched && (h.in_title || h.in_area) && h.captured < (int)sizeof h.capture - 1 && c)
				h.capture[h.captured++] = c;
			break;
		}
		}
	}
}

static void free_page(void)
{
	for (int i = 0; i < n_items; i++)
		free(item(i)->edited);
	while (n_blocks)
		munmap(blocks[--n_blocks], BLOCK);
	n_text = n_para = text_bytes = n_items = n_anchors = full = room_left = 0;
	*title = 0;
	memset(&h, 0, sizeof h);
}

static void end_page(void)
{
	int was_full = full;
	if (h.ent_len)
		end_entity(0);
	utf_bytes();
	flush_para();
	if (was_full) {
		/* in the place of the last lines, there is no other */
		static const char *const note = "The rest of the page is left out, there is not enough memory.";
		struct pos p = { n_text - 1, 0, 0 };
		if (n_text && (p.at = text[p.block].last, at(p)->len >= strlen(note))) {
			struct para *q = at(p);
			memset(q + 1, ' ', q->len);
			memcpy(q + 1, note, strlen(note));
			q->style = S_HEAD;
			q->hang = 0;
		} else if (n_text && text[p.block].used + 100 < BLOCK) {
			full = 0;
			store(note, strlen(note), S_HEAD, 0, 0, 1);
			full = 1;
		}
	}
	if (!n_para) {
		full = 0;
		static const char *const none = "There is no text on this page. It may need JavaScript, which web does not have.";
		store(none, strlen(none), 0, 0, 0, 0);
	}
}

/* ---- lines ---- */

/* style of a character: what it is, and in 'of' the number of its item + 1 */
enum { C_BOLD = 1 << 21, C_NUMBER = 1 << 22, C_FIELD = 1 << 23 };
static uint32_t *cell;			/* in a block of its own, like the next two */
static uint16_t *of, *start_of;		/* start_of: where each row begins */
static int n_cells, n_rows;
static int numbers = 1;

static void add_cell(unsigned c, int style, int number)
{
	if (n_cells < CELLS && harmless(c)) {
		cell[n_cells] = c | style;
		of[n_cells++] = number > 65535 ? 0 : number;
	}
}

static int add_text(const char *s, int style, int number)
{
	int count = 0;
	while (*s) {
		unsigned c;
		int n = decode(s, &c);
		if (!n)
			n = 1, c = '?';
		if (*s == '\n' || *s == '\t')
			c = ' ';
		add_cell(c, style, number);
		s += n;
		count++;
	}
	return count;
}

static const char *current(struct item *it)
{
	return it->edited ? it->edited : it->value;
}

static void add_item(int i)
{
	struct item *it = item(i);
	char s[16];
	int n = 0;
	if (numbers) {
		snprintf(s, sizeof s, "[%d]", i + 1);
		add_text(s, C_NUMBER, i + 1);
	}
	switch (it->kind) {
	case FIELD:
		n = add_text(current(it), C_FIELD, i + 1);
		break;
	case SECRET:
		for (const char *p = current(it); *p; p++)
			if ((*p & 0xc0) != 0x80)
				add_cell('*', C_FIELD, i + 1), n++;
		break;
	case CHECK: case RADIO:
		add_text(it->on ? "(x)" : "( )", C_FIELD, i + 1);
		break;
	case CHOICE:
		add_text("<", C_FIELD, i + 1);
		add_text(current(it), C_FIELD, i + 1);
		add_text(">", C_FIELD, i + 1);
	}
	if (it->kind == FIELD || it->kind == SECRET)
		for (; n < 14; n++)
			add_cell('_', C_FIELD, i + 1);
}

/* Makes the rows of a paragraph at this width. */
static void lay_out(struct para *p)
{
	const char *s = (char *)(p + 1), *end = s + p->len;
	int number = 0, bold = p->style & S_HEAD ? C_BOLD : 0, style = bold, n = 0;

	n_cells = n_rows = 0;
	if (p->style & S_RULE)
		while (n_cells < cols - 1)
			add_cell('-', C_NUMBER, 0);
	else while (s < end) {
		if (*s == M_LINK || *s == M_AGAIN) {
			int i = (s[1] & 0x3f) << 12 | (s[2] & 0x3f) << 6 | (s[3] & 0x3f);
			number = i < n_items ? i + 1 : 0;
			if (*s == M_LINK && number)
				add_item(i);
			s += 4;
			continue;
		}
		if (*s >= M_END && *s <= M_PLAIN) {
			if (*s == M_END)
				number = 0;
			else
				style = *s == M_BOLD ? C_BOLD : bold;
			s++;
			continue;
		}
		unsigned c;
		int b = decode(s, &c);
		add_cell(b ? c : '?', style, number);
		s += b ? b : 1;
	}
	int indent = p->indent > cols / 3 ? cols / 3 : p->indent;
	do {
		int left = cols - indent + (n ? 0 : p->hang > indent ? indent : p->hang), i = n, stop = -1;
		start_of[n_rows++] = n;
		while (i < n_cells) {
			unsigned c = cell[i] & 0x1fffff;
			int w = width(c);
			if (w > left)
				break;
			left -= w;
			i++;
			if (c == ' ')
				stop = i;
		}
		if (i < n_cells) {
			if ((cell[i] & 0x1fffff) == ' ')
				stop = i;
			if (stop > n && (!(p->style & S_PRE) || stop > n + cols / 2))
				i = stop;
			if (i == n)
				i++;
			while (i < n_cells && (cell[i] & 0x1fffff) == ' ' && !(p->style & S_PRE))
				i++;
		}
		n = i;
	} while (n < n_cells);
	start_of[n_rows] = n_cells;
}

static int height(struct pos p)
{
	lay_out(at(p));
	return n_rows + at(p)->gap;
}

/* ---- screen ---- */

static struct pos top;
static int selected = -1;
static int seen[ROWS * 4], n_seen;	/* the items on the display */
static int first_seen, percent;
static int want_para = -1, want_row;	/* where to go when that much is loaded */
static uint32_t want_anchor;

static int mode;	/* what is being typed, 0 nothing */
static char prompt[48], input[INPUT];
static int in_len, in_pos;
static char note[200];
static int loading;
static long loaded;

static unsigned shown[ROWS];
static char out[4096];
static int out_len;
static char buf[COLS * 24];	/* one row with its colors */

static void flush(void)
{
	for (int i = 0, n; i < out_len; i += n)
		if ((n = write(1, out + i, out_len - i)) < 0) {
			if (errno != EINTR)
				break;
			n = 0;
		}
	out_len = 0;
}

static void put(const char *s, int n)
{
	if (out_len + n > (int)sizeof out)
		flush();
	if (n <= (int)sizeof out) {
		memcpy(out + out_len, s, n);
		out_len += n;
	}
}

/* Writes a row if it is not on the screen already. */
static void row(int y, const char *s, int n)
{
	unsigned x = 2166136261u;
	char head[24];
	for (int i = 0; i < n; i++)
		x = (x ^ (unsigned char)s[i]) * 16777619u;
	if (y >= ROWS || shown[y] == x)
		return;
	shown[y] = x;
	put(head, sprintf(head, "\033[%d;1H\033[0m\033[K", y + 1));
	put(s, n);
	put("\033[0m", 4);	/* not \033[K here, it takes the last character of a full row */
}

static int up(int n)
{
	int moved = 0;
	while (n-- && n_text) {
		if (top.row)
			top.row--;
		else if (previous(&top))
			top.row = height(top) - 1;
		else
			break;
		moved = 1;
	}
	return moved;
}

/* Rows from the top to the end, but no more than 'most'. */
static int below(int most)
{
	struct pos p = top;
	int n = -top.row;
	do
		n += height(p);
	while (n < most && next(&p));
	return n < most ? n : most;
}

static int down(int n)
{
	int moved = 0, view = rows - 1;
	while (n-- && n_text && below(view + 1) > view) {
		if (top.row + 1 < height(top))
			top.row++;
		else if (!next(&top))
			break;
		moved = 1;
	}
	return moved;
}

/* The escape sequences for one row of the paragraph that was laid out last. */
static int paint(char *buf, int size, struct para *p, int r, int colors)
{
	int n = 0, style = -1;
	int indent = p->indent > cols / 3 ? cols / 3 : p->indent;
	int from = r ? indent : indent - (p->hang > indent ? indent : p->hang);

	for (int i = 0; i < from; i++)
		buf[n++] = ' ';
	for (int i = start_of[r]; i < start_of[r + 1] && n < size - 40; i++) {
		int kind = of[i] ? item(of[i] - 1)->kind : -1;
		int s = of[i] && of[i] == selected + 1 ? 1 : cell[i] & C_NUMBER ? 2 : cell[i] & C_FIELD || kind == SUBMIT ? 3
			: of[i] ? 4 : cell[i] & C_BOLD ? (p->style & S_TOP ? 5 : 6) : 0;
		if (s != style && colors)
			n += sprintf(buf + n, "\033[0%sm", s == 1 ? ";7" : s == 2 ? ";1;30" : s == 3 ? ";1;35" : s == 4 ? ";36"
				     : s == 5 ? ";1;33" : s == 6 ? ";1" : "");
		style = s;
		n += encode(buf + n, cell[i] & 0x1fffff);
	}
	if (!colors)
		while (n && buf[n - 1] == ' ')
			n--;
	return n;
}

/* Fits text into 'room' columns, returns how many it took. */
static int fit(char *to, int size, const char *s, int room)
{
	int used = 0, n = 0;
	while (*s && n < size - 5) {
		unsigned c;
		int b = decode(s, &c);
		if (!b)
			b = 1, c = '?';
		s += b;
		if (!harmless(c))
			continue;
		if (used + width(c) > room)
			break;
		used += width(c);
		n += encode(to + n, c);
	}
	to[n] = 0;
	return used;
}

static void draw(void)
{
	char left[COLS * 4 + 8], right[40];
	int view, y = 0;

	if (!raw_mode)
		return;
	if (resized) {
		struct winsize ws;
		resized = 0;
		if (!ioctl(1, TIOCGWINSZ, &ws) && ws.ws_row && ws.ws_col)
			rows = ws.ws_row, cols = ws.ws_col;
		rows = rows < 4 ? 4 : rows > ROWS ? ROWS : rows;
		cols = cols < 20 ? 20 : cols > COLS ? COLS : cols;
		memset(shown, 0, sizeof shown);
		put("\033[0m\033[2J", 8);
	}
	put("\033[?25l", 6);
	view = rows - 1;
	n_seen = first_seen = percent = 0;
	if (n_text) {
		struct pos p = top;
		int h1 = height(p);
		if (p.row >= h1)
			p.row = top.row = h1 - 1;
		int short_by = view - below(view);
		if (short_by > 0 && up(short_by))
			p = top;
		int skip = p.row, bytes = 0, more = 1;
		for (int i = 0; i < p.block; i++)
			bytes += text[i].used;
		while (y < view && more) {
			struct para *q = at(p);
			lay_out(q);
			for (int r = skip; r < n_rows + q->gap && y < view; r++, y++) {
				int line = r - q->gap;
				if (line < 0) {
					row(y, "", 0);
					continue;
				}
				for (int i = start_of[line]; i < start_of[line + 1]; i++)
					if (of[i] && (!n_seen || seen[n_seen - 1] != of[i] - 1) && n_seen < ROWS * 4)
						seen[n_seen++] = of[i] - 1;
				row(y, buf, paint(buf, sizeof buf, q, line, 1));
			}
			skip = 0;
			percent = text_bytes ? (int)((bytes + p.at + size_of(q)) * 100L / text_bytes) : 100;
			int block_before = p.block;
			more = next(&p);
			if (more && p.block != block_before)
				bytes += text[block_before].used;
		}
	}
	for (; y < view; y++)
		row(y, "", 0);

	if (mode) {
		/* the part of the input with the cursor in it */
		int label = fit(left, sizeof left, prompt, cols - 12), used = 0, from = in_pos, n;
		unsigned c;
		int hide = mode == SECRET + 100;
		while (from > 0) {
			int p = from - 1;
			while (p > 0 && (input[p] & 0xc0) == 0x80)
				p--;
			if (!decode(input + p, &c))
				c = '?';
			if (used + width(c) > cols - label - 2)
				break;
			used += width(c);
			from = p;
		}
		int cursor = used;
		for (n = in_pos; n < in_len;) {
			int b = decode(input + n, &c);
			if (!b)
				b = 1, c = '?';
			if (used + width(c) > cols - label - 2)
				break;
			used += width(c);
			n += b;
		}
		int k = sprintf(buf, "\033[1;33m%s\033[0m ", left);
		if (hide)
			for (int i = from; i < n; i++) {
				if ((input[i] & 0xc0) != 0x80)
					buf[k++] = '*';
			}
		else {
			char part[COLS * 4 + 8];
			snprintf(part, sizeof part, "%.*s", n - from, input + from);
			fit(left, sizeof left, part, cols);
			k += sprintf(buf + k, "%s", left);
		}
		row(rows - 1, buf, k);
		put(buf, sprintf(buf, "\033[%d;%dH\033[?25h", rows, label + 2 + cursor));
	} else {
		char what[URL_MAX + 40];
		if (loading)
			snprintf(right, sizeof right, " %ld KB ", loaded / 1024);
		else
			snprintf(right, sizeof right, "%s %d%% ", !strncmp(page_url, "http:", 5) ? " open" : "", percent);
		if (*note)
			copy(what, note, sizeof what);
		else if (selected >= 0 && selected < n_items && item(selected)->kind == LINK)
			copy(what, item(selected)->value, sizeof what);
		else if (page_status >= 400)
			snprintf(what, sizeof what, "%d %s", page_status, *title ? title : page_url);
		else
			copy(what, *title ? title : page_url, sizeof what);
		int room = cols - (int)strlen(right) - 1, used = fit(left, sizeof left, what, room);
		row(rows - 1, buf, sprintf(buf, "\033[7m %s%*s%s", left, room - used, "", right));
	}
	flush();
}

static void message(const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	vsnprintf(note, sizeof note, format, ap);
	va_end(ap);
}

static void end_screen(void)
{
	if (!raw_mode)
		return;
	raw_mode = 0;
	put("\033[0m\033[2J\033[H\033[?25h", 17);
	flush();
	tcsetattr(0, TCSAFLUSH, &saved_tio);
}

static void start_screen(void)
{
	struct termios tio = saved_tio;
	tio.c_iflag &= ~(ICRNL | IXON | ISTRIP | INLCR);
	tio.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
	tio.c_cc[VMIN] = 1;
	tio.c_cc[VTIME] = 0;
	tcsetattr(0, TCSAFLUSH, &tio);
	raw_mode = 1;
	resized = 1;
}

/* ---- places ---- */

static int number_of(struct pos p)
{
	int n = 0;
	while (previous(&p))
		n++;
	return n;
}

static void go_to(int para, int r)
{
	top = (struct pos){ 0, 0, 0 };
	while (para-- > 0 && next(&top))
		;
	top.row = r;
	selected = -1;
}

/* Goes where a link or the way back wanted to, once it is there. */
static void arrive(int finished)
{
	if (want_anchor)
		for (int i = n_anchors - 1; i >= 0; i--)
			if (anchor_mem[i / ANCHORS][i % ANCHORS].hash == want_anchor) {
				want_para = anchor_mem[i / ANCHORS][i % ANCHORS].para;
				want_row = 0;
			}
	if (want_para >= 0 && (finished || n_para > want_para + rows)) {
		go_to(want_para, want_row);
		want_para = -1;
		want_anchor = 0;
	}
	if (finished) {
		want_para = -1;
		want_anchor = 0;
	}
}

/* ---- loading ---- */

static struct { char *url; int para, row; } past[HISTORY];
static int n_past;

static char *go_url, *go_post;		/* what to load next, from malloc */
static int go_back, go_para, go_row, coming_back;
static CURL *curl;
static int began, plain_ok, dump;
static char bookmarks[256];

static void poll_keys(int wait);

/* A link in full. Only leads out of the web if it came from the user. */
static int resolve(const char *from, const char *rel, char *to, int size, int trusted)
{
	char clean[URL_MAX * 2], *p = clean, *all = NULL;
	CURLU *u = curl_url();
	int ok = 0;

	for (; *rel && p < clean + sizeof clean - 4; rel++) {
		unsigned char c = *rel;
		if (c == '\n' || c == '\r' || c == '\t' || (c == ' ' && !rel[strspn(rel, " ")]))
			continue;
		if (c <= ' ' || c >= 0x7f || c == '"' || c == '<' || c == '>')
			p += sprintf(p, "%%%02X", c);
		else
			*p++ = c;
	}
	*p = 0;
	if (u && !(*from && strncmp(from, "about:", 6) && curl_url_set(u, CURLUPART_URL, from, 0))
	    && !(*clean && curl_url_set(u, CURLUPART_URL, clean, 0))
	    && !curl_url_get(u, CURLUPART_URL, &all, 0) && (int)strlen(all) < size) {
		ok = !strncasecmp(all, "http://", 7) || !strncasecmp(all, "https://", 8)
			|| (!strncasecmp(all, "file:", 5) && (trusted || !strncasecmp(from, "file:", 5)));
		if (ok)
			strcpy(to, all);
	}
	curl_free(all);
	curl_url_cleanup(u);
	return ok;
}

static void unescape(char *s)
{
	char *to = s;
	unsigned v;
	for (; *s; s++)
		if (*s == '%' && s[1] && s[2] && sscanf(s + 1, "%2x", &v) == 1 && v) {
			*to++ = v;
			s += 2;
		} else
			*to++ = *s;
	*to = 0;
}

static void remember(void)
{
	char *copy_of = strdup(page_url);
	if (!copy_of)
		return;
	if (n_past == HISTORY) {
		free(past[0].url);
		memmove(past, past + 1, sizeof past[0] * --n_past);
	}
	past[n_past].url = copy_of;
	past[n_past].para = n_text ? number_of(top) : 0;
	past[n_past++].row = top.row;
}

static int same_page(const char *a, const char *b)
{
	int n = strcspn(a, "#");
	return n == (int)strcspn(b, "#") && !strncmp(a, b, n);
}

static void set_anchor(const char *url)
{
	const char *f = strchr(url, '#');
	want_anchor = 0;
	if (f && f[1]) {
		char name[300];
		copy(name, f + 1, sizeof name);
		unescape(name);
		want_anchor = hash(name);
	}
}

static void go(const char *url, const char *post)
{
	if (!post && !page_post && strchr(url, '#') && same_page(url, page_url) && n_text && !loading) {
		remember();
		copy(page_url, url, sizeof page_url);
		set_anchor(url);
		arrive(1);
		return;
	}
	free(go_url);
	free(go_post);
	go_url = strdup(url);
	go_post = post ? strdup(post) : NULL;
	go_back = 0;
}

static void go_link(const char *rel)
{
	char to[URL_MAX];
	if (resolve(*base ? base : page_url, rel, to, sizeof to, 0)) {
		/* the search engine counts clicks with a page in between, the address is in it */
		char *real = strstr(to, "duckduckgo.com/l/?uddg=");
		if (real) {
			char direct[URL_MAX];
			copy(direct, real + 23, sizeof direct);
			direct[strcspn(direct, "&")] = 0;
			unescape(direct);
			resolve("", direct, to, sizeof to, 0);	/* leaves it alone if that fails */
		}
		go(to, NULL);
	} else
		message("web can not open %.100s", rel);
}

/* What was typed: an address, or words to search for. */
static void go_typed(const char *s)
{
	char to[URL_MAX], full_url[URL_MAX];
	s += strspn(s, " ");
	if (!*s)
		return;
	if (!strncmp(s, "about:", 6)) {
		go(s, NULL);
		return;
	}
	if (*s == '/')
		snprintf(full_url, sizeof full_url, "file://%s", s);
	else if (strstr(s, "://"))
		copy(full_url, s, sizeof full_url);
	else if (!strpbrk(s, " ") && (strchr(s, '.') || !strncmp(s, "localhost", 9)))
		snprintf(full_url, sizeof full_url, "https://%s", s);
	else {
		int n = sprintf(full_url, "%s", SEARCH);
		for (; *s && n < (int)sizeof full_url - 4; s++)
			if (*s == ' ')
				full_url[n++] = '+';
			else if (strchr("&+#%?=\"<>", *s) || (*s & 0x80))
				n += sprintf(full_url + n, "%%%02X", (unsigned char)*s);
			else
				full_url[n++] = *s;
		full_url[n] = 0;
	}
	if (resolve("", full_url, to, sizeof to, 1))
		go(to, NULL);
	else
		message("This is no address: %.100s", s);
}

static void back(void)
{
	if (loading && !began) {	/* the page before is still the one on the display */
		loading = 0;
		return;
	}
	if (!n_past) {
		message("There is no page before this one");
		return;
	}
	n_past--;
	char *url = past[n_past].url;
	if (same_page(url, page_url) && !page_post && !loading) {
		copy(page_url, url, sizeof page_url);
		go_to(past[n_past].para, past[n_past].row);
		free(url);
		return;
	}
	free(go_url);
	free(go_post);
	go_post = NULL;
	go_url = url;
	go_back = 1;
	go_para = past[n_past].para;
	go_row = past[n_past].row;
}

/* The first byte of a new page is there: the old one goes. */
static void begin_page(const char *url, int post)
{
	if (mode && mode != 'g') {
		mode = 0;
		in_len = in_pos = 0;
	}
	if (!coming_back && !began && strcmp(url, page_url) && n_text)
		remember();
	began = 1;
	free_page();
	copy(page_url, url, sizeof page_url);
	*base = 0;
	page_status = 0;
	page_post = post;
	top = (struct pos){ 0, 0, 0 };
	selected = -1;
}

static size_t arrived(char *data, size_t size, size_t count, void *post)
{
	size_t n = size * count;
	if (!began) {
		char *url = NULL, *type = NULL;
		long status = 0;
		curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &type);
		curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &url);
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
		int html = !type || strcasestr(type, "html");
		if (type && !html && strncasecmp(type, "text/", 5) && !strcasestr(type, "json") && !strcasestr(type, "xml")) {
			message("This is %.60s, web only shows text", type);
			plain_ok = 1;
			return 0;
		}
		/* a file has no type */
		if (!type && url && !strncasecmp(url, "file:", 5)) {
			const char *dot = strrchr(url, '.');
			html = dot && !strncasecmp(dot, ".htm", 4);
		}
		begin_page(url ? url : "", post != NULL);
		page_status = status;
		h.plain = h.pre = !html;
	}
	loaded += n;
	feed(data, n);
	arrive(0);
	return full ? 0 : n;
}

static int while_loading(void *p, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
	static long last;
	static int last_para;
	(void)p, (void)a, (void)b, (void)c, (void)d;
	poll_keys(0);
	/* every row while the display fills, later only the number at the end */
	if (now_ms() - last > (began && last_para < rows && n_para > last_para ? 150 : 700)) {
		draw();
		last = now_ms();
		last_para = n_para;
	}
	return quit || go_url || !loading;
}

#ifdef __XTENSA__
/* The certificates one by one. mbedTLS would read the whole file into one piece of
   memory, for which it needs a free block of 64 KB. They stay for the next page. */
static mbedtls_x509_crt trusted;

static CURLcode load_certificates(CURL *c, void *config, void *path)
{
	static char pem[8192];
	static int loaded_all;
	int n = 0, inside = 0, count = 0;
	(void)c;
	if (!loaded_all) {
		FILE *f = fopen(path, "r");
		if (!f)
			return CURLE_SSL_CACERT_BADFILE;
		mbedtls_x509_crt_free(&trusted);
		mbedtls_x509_crt_init(&trusted);
		while (fgets(pem + n, sizeof pem - n, f)) {
			if (!strncmp(pem + n, "-----BEGIN CERT", 15))
				inside = 1;
			if (!inside)
				continue;
			int end = !strncmp(pem + n, "-----END CERT", 13);
			n += strlen(pem + n);
			if (!end && n < (int)sizeof pem - 1)
				continue;
			int error = end ? mbedtls_x509_crt_parse(&trusted, (unsigned char *)pem, n + 1) : 0;
			if (error == MBEDTLS_ERR_X509_ALLOC_FAILED
			    || error == MBEDTLS_ERR_X509_CERT_UNKNOWN_FORMAT + MBEDTLS_ERR_PEM_ALLOC_FAILED
			    || error == MBEDTLS_ERR_PEM_ALLOC_FAILED) {
				fclose(f);
				return CURLE_OUT_OF_MEMORY;
			}
			count += end && !error;
			n = inside = 0;
		}
		fclose(f);
		if (!count)
			return CURLE_SSL_CACERT_BADFILE;
		loaded_all = 1;
	}
	mbedtls_ssl_conf_ca_chain(config, &trusted, NULL);
	return CURLE_OK;
}
#endif

static int set_up(void)
{
	const char *ca = getenv("CURL_CA_BUNDLE");
	if (!(curl = curl_easy_init()))
		return 0;
	curl_easy_setopt(curl, CURLOPT_USERAGENT, AGENT);
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https,file");
	curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 40L);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_MAXCONNECTS, 1L);
	curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, while_loading);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, arrived);
#ifdef __XTENSA__
	if (!ca || !*ca)
		ca = "/usr/share/ca-certificates/ca-bundle.crt";
	curl_easy_setopt(curl, CURLOPT_CAINFO, NULL);
	curl_easy_setopt(curl, CURLOPT_SSL_CTX_FUNCTION, load_certificates);
	curl_easy_setopt(curl, CURLOPT_SSL_CTX_DATA, (void *)ca);
#else
	if (ca && *ca)
		curl_easy_setopt(curl, CURLOPT_CAINFO, ca);
#endif
	return 1;
}

static void feed_text(const char *s)
{
	feed(s, strlen(s));
}

/* Text of others inside of a page of our own */
static void feed_quoted(const char *s)
{
	for (; *s; s++)
		if (*s == '<')
			feed_text("&lt;");
		else if (*s == '&')
			feed_text("&amp;");
		else if (*s == '"')
			feed_text("&quot;");
		else
			feed(s, 1);
}

static void own_page(const char *url)
{
	char line[URL_MAX + 200];
	began = 0;
	begin_page(url, 0);
	if (!strcmp(url, "about:help")) {
		feed_text("<title>Help</title><h1>Keys</h1><pre>"
			"roll up, down     scroll\n"
			"roll left, right  the link before, the next link\n"
			"click, Enter      open the link, fill the field\n"
			"1 2 3 ...         the link with this number\n"
			"Space, -          a page down, up\n"
			"b, Backspace      back\n"
			"g                 an address, or words to search\n"
			"/ and n           find on the page, again\n"
			"h                 the next heading\n"
			"t, e              top, end\n"
			"u                 the address of the page\n"
			"m                 keep it on the first page\n"
			"r                 load again\n"
			"#                 link numbers on or off\n"
			"s                 the first page\n"
			"Esc, x            stop loading\n"
			"q                 quit</pre>"
			"<p>Pages that need JavaScript do not work. \"open\" below means that the connection "
			"is not encrypted. Cookies are gone when web ends. The kept pages are in the file ~/.web.");
	} else {
		feed_text("<title>web</title><h1>web</h1><form action='https://lite.duckduckgo.com/lite/'>"
			"<input name=q> <input type=submit value=Search></form>"
			"<p>Click to type. <b>g</b> takes an address, <b>?</b> shows the keys.<h2>Kept pages</h2><ul>");
		FILE *f = fopen(bookmarks, "r");
		int any = 0;
		while (f && fgets(line, sizeof line, f)) {
			line[strcspn(line, "\r\n")] = 0;
			char *name = line + strcspn(line, " ");
			if (*name)
				*name++ = 0;
			if (!*line || *line == '#')
				continue;
			feed_text("<li><a href=\"");
			feed_quoted(line);
			feed_text("\">");
			feed_quoted(*name ? name : line);
			feed_text("</a>");
			any = 1;
		}
		if (f)
			fclose(f);
		feed_text(any ? "</ul>" : "</ul><p>None yet, <b>m</b> keeps a page.<ul>"
			"<li><a href='https://en.wikipedia.org/wiki/Main_Page'>Wikipedia</a>"
			"<li><a href='https://news.ycombinator.com/'>Hacker News</a>"
			"<li><a href='https://github.com/steitec/t-linux/wiki'>T-Linux wiki</a></ul>");
	}
	end_page();
	arrive(1);
	/* right into the search */
	if (!strcmp(url, "about:start") && want_para < 0)
		selected = 0;
}

/* Returns 0 if there is a new page. */
static int load(void)
{
	char error[CURL_ERROR_SIZE] = "", *url = go_url, *post = go_post;

	go_url = go_post = NULL;
	*note = 0;
	coming_back = go_back;
	want_para = go_back ? go_para : -1;
	want_row = go_row;
	want_anchor = 0;
	if (!go_back)
		set_anchor(url);
	if (!strncmp(url, "about:", 6)) {
		own_page(url);
		free(url);
		free(post);
		return 0;
	}
	message("Loading %.150s", strstr(url, "://") ? strstr(url, "://") + 3 : url);
	loading = 1;
	loaded = began = plain_ok = 0;
	draw();
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, post);
	if (post)
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post);
	else
		curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
	CURLcode code = curl_easy_perform(curl);
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, NULL);
	if (!code && !began) {	/* a page without a single byte */
		long status = 0;
		begin_page(url, post != NULL);
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
		page_status = status;
	}
	int stopped = !loading || go_url || quit;
	loading = 0;
	if (began) {
		int cut = full;
		end_page();
		arrive(1);
		*note = 0;
		if (cut)
			message("Only a part of the page fits into the memory");
		else if (code)
			message(stopped ? "Stopped" : "The connection broke, this is a part of the page");
	} else if (!plain_ok) {
		want_para = -1;
		want_anchor = 0;
		if (stopped)
			message("Stopped");
		else
			message("%s", *error ? error : curl_easy_strerror(code));
	}
	free(url);
	free(post);
	return code && !began;
}

/* ---- forms ---- */

static int add_pair(char *to, int n, const char *name, const char *v)
{
	if (!*name)
		return n;
	if (n < 0 || n + 3 * (strlen(name) + strlen(v)) + 3 > 8192)
		return -1;
	if (n)
		to[n++] = '&';
	for (int part = 0; part < 2; part++) {
		for (const char *s = part ? v : name; *s; s++)
			if (*s == ' ')
				to[n++] = '+';
			else if ((*s >= '0' && *s <= '9') || ((*s | 32) >= 'a' && (*s | 32) <= 'z') || strchr("-._*", *s))
				to[n++] = *s;
			else
				n += sprintf(to + n, "%%%02X", (unsigned char)*s);
		if (!part)
			to[n++] = '=';
	}
	to[n] = 0;
	return n;
}

static void submit(struct item *by, int sure)
{
	struct form *f = by->form;
	char to[URL_MAX];
	int n = 0, secret = 0;

	if (!resolve(*base ? base : page_url, *f->action ? f->action : page_url, to, sizeof to, 0)) {
		message("web can not send this form");
		return;
	}
	char *body = malloc(8192);
	if (!body)
		return;
	*body = 0;
	for (struct pair *p = f->hidden; p; p = p->next)
		n = add_pair(body, n, p->name, p->value);
	for (int i = 0; i < n_items; i++) {
		struct item *it = item(i);
		if (it->form != f || it->kind == LINK || (it->kind == SUBMIT && it != by)
		    || ((it->kind == CHECK || it->kind == RADIO) && !it->on))
			continue;
		const char *v = current(it);
		if (it->kind == CHOICE)
			for (struct pair *o = it->options; o; o = o->next)
				if (o->name == v) {
					v = o->value;
					break;
				}
		secret |= it->kind == SECRET && *v;
		n = add_pair(body, n, it->name, v);
	}
	if (n < 0)
		message("There is too much in this form");
	else if (secret && strncasecmp(to, "https:", 6) && !sure) {
		mode = 'y';
		copy(prompt, "Send the password unencrypted? (y/n)", sizeof prompt);
		in_len = in_pos = *input = 0;
		selected = -1;
		for (int i = 0; i < n_items; i++)
			if (item(i) == by)
				selected = i;
	} else if (f->post && !strstr(to, "://lite.duckduckgo.com/"))	/* this one takes both, and with GET the way back works */
		go(to, body);
	else {
		to[strcspn(to, "?#")] = 0;
		if (strlen(to) + n + 2 > sizeof to)
			message("There is too much in this form");
		else {
			strcat(strcat(to, "?"), body);
			go(to, NULL);
		}
	}
	free(body);
}

static void set_value(struct item *it, const char *s)
{
	char *v = strdup(s);
	if (v) {
		free(it->edited);
		it->edited = v;
	}
}

static void begin_input(int m, const char *label, const char *s)
{
	mode = m;
	copy(prompt, label, sizeof prompt);
	copy(input, s, sizeof input);
	in_len = in_pos = strlen(input);
}

static void activate(int i)
{
	struct item *it = item(i);
	selected = i;
	switch (it->kind) {
	case LINK:
		go_link(it->value);
		break;
	case FIELD: case SECRET:
		begin_input(it->kind + 100, *it->name && strlen(it->name) < 15 ? it->name : "Text", current(it));
		strcat(prompt, ":");
		break;
	case CHECK:
		it->on = !it->on;
		break;
	case RADIO:
		for (int k = 0; k < n_items; k++)
			if (item(k)->kind == RADIO && item(k)->form == it->form && !strcmp(item(k)->name, it->name))
				item(k)->on = 0;
		it->on = 1;
		break;
	case CHOICE:
		begin_input(CHOICE + 100, "Starts with (empty: next):", "");
		break;
	case SUBMIT:
		submit(it, 0);
	}
}

static void typed_field(struct item *it)
{
	int fields = 0, buttons = 0, last = 1;
	set_value(it, input);
	for (int i = 0; i < n_items; i++) {
		struct item *k = item(i);
		if (k->form != it->form)
			continue;
		if (k->kind == FIELD || k->kind == SECRET) {
			fields++;
			last = k == it;
		}
		buttons += k->kind == SUBMIT;
	}
	if (fields == 1 || (!buttons && last)) {
		submit(it, 0);
		return;
	}
	/* on to the next field or button */
	for (int i = selected + 1; i < n_items; i++)
		if (item(i)->form == it->form && item(i)->kind != LINK) {
			selected = i;
			break;
		}
}

static void choose(struct item *it)
{
	struct pair *o = it->options;
	if (!in_len) {
		while (o && o->name != it->value)
			o = o->next;
		o = o && o->next ? o->next : it->options;
	} else
		while (o && strncasecmp(o->name, input, in_len))
			o = o->next;
	if (o)
		it->value = o->name;
	else
		message("There is no such choice");
}

/* ---- keys ---- */

static char wanted[100];

static int low(unsigned c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c < 0xdf && c != 0xd7) ? c + 32 : c;
}

static void find(void)
{
	unsigned want[100];
	int n = 0;
	struct pos p = top;
	for (const char *s = wanted; *s && n < 99;) {
		int b = decode(s, &want[n]);
		s += b ? b : 1;
		if (b)
			want[n] = low(want[n]), n++;
	}
	if (!n || !n_text)
		return;
	/* after the first row, which is where the last one was found */
	for (int first = p.row + 1; ; first = 0) {
		struct para *q = at(p);
		lay_out(q);
		for (int r = first > q->gap ? first - q->gap : 0; r < n_rows; r++)
			for (int i = start_of[r]; i < start_of[r + 1]; i++) {
				int k = 0;
				while (k < n && i + k < n_cells && low(cell[i + k] & 0x1fffff) == (int)want[k])
					k++;
				if (k == n) {
					top = p;
					top.row = r + q->gap;
					selected = -1;
					return;
				}
			}
		if (!next(&p))
			break;
	}
	message("Not found below: %.80s", wanted);
}

static void heading(void)
{
	struct pos p = top;
	while (n_text && next(&p))
		if (at(p)->style & S_HEAD) {
			top = p;
			selected = -1;
			return;
		}
	message("There is no heading below");
}

static void keep_page(void)
{
	char name[sizeof title * 2];
	FILE *f;
	if (strncmp(page_url, "http", 4)) {
		message("Only pages from the web can be kept");
		return;
	}
	fit(name, sizeof name, title, 60);
	if (!(f = fopen(bookmarks, "a"))) {
		message("%s: %s", bookmarks, strerror(errno));
		return;
	}
	int bad = fprintf(f, "%s %s\n", page_url, name) < 0;
	if (fclose(f) || bad)
		message("%s: %s", bookmarks, strerror(errno));
	else
		message("Kept, s shows it");
}

/* The next link on the display, or the display moves on. */
static void step(int by)
{
	int i = 0;
	draw();
	while (i < n_seen && seen[i] != selected)
		i++;
	if (i == n_seen)
		i = by > 0 ? -1 : n_seen;
	i += by;
	if (i < 0 || i >= n_seen) {
		int old = selected;
		if (by > 0 ? !down((rows - 1) / 2) : !up((rows - 1) / 2))
			return;
		draw();
		for (i = by > 0 ? 0 : n_seen - 1; i >= 0 && i < n_seen; i += by)
			if (old < 0 || (by > 0 ? seen[i] > old : seen[i] < old))
				break;
		if (i < 0 || i >= n_seen) {
			selected = -1;
			return;
		}
	}
	selected = seen[i];
}

static void scroll(int by)
{
	want_para = -1;		/* the user knows better */
	want_anchor = 0;
	if (by > 0)
		down(by);
	else
		up(-by);
	draw();
	for (int i = 0; i < n_seen; i++)
		if (seen[i] == selected)
			return;
	selected = -1;
}

static void enter(void)
{
	int m = mode;
	mode = 0;
	if (m == 'g')
		go_typed(input);
	else if (m == '#') {
		int n = atoi(input);
		if (n > 0 && n <= n_items)
			activate(n - 1);
		else if (in_len)
			message("There is no link %d", n);
	} else if (m == '/') {
		if (in_len)
			copy(wanted, input, sizeof wanted);
		find();
	} else if (m == 'y') {
		if ((*input | 32) == 'y' && selected >= 0)
			submit(item(selected), 1);
		else
			message("Not sent");
	} else if (selected >= 0 && selected < n_items) {
		if (m == CHOICE + 100)
			choose(item(selected));
		else if (m >= 100)
			typed_field(item(selected));
	}
	if (!mode)
		in_len = in_pos = *input = 0;
}

static void insert(const char *s, int n)
{
	if (in_len + n >= INPUT)
		return;
	memmove(input + in_pos + n, input + in_pos, in_len - in_pos + 1);
	memcpy(input + in_pos, s, n);
	in_len += n;
	in_pos += n;
}

static void erase(int from, int to)
{
	memmove(input + from, input + to, in_len - to + 1);
	in_len -= to - from;
	in_pos = from;
}

static int before(int p)
{
	while (p > 0 && (input[--p] & 0xc0) == 0x80)
		;
	return p;
}

static int after(int p)
{
	while (p < in_len && (input[++p] & 0xc0) == 0x80)
		;
	return p;
}

static void escape(void)
{
	if (mode) {
		mode = 0;
		in_len = in_pos = *input = 0;
	} else if (loading)
		loading = 0;
	else
		selected = -1;
}

static void browse(int c)
{
	*note = 0;
	switch (c) {
	case '\r': case '\n':
		if (selected >= 0 && selected < n_items)
			activate(selected);
		else
			step(1);
		break;
	case ' ': case 'F' - 64: scroll(rows - 3); break;
	case '-': case 'B' - 64: scroll(3 - rows); break;
	case '\t': step(1); break;
	case 'b': case 8: case 127: back(); break;
	case 'g': begin_input('g', "Go to:", ""); break;
	case 'u': begin_input('g', "Go to:", page_url); break;
	case '/': begin_input('/', "Find:", ""); break;
	case 'n': find(); break;
	case 'h': heading(); break;
	case 't': go_to(0, 0); break;
	case 'e':
		if (n_text) {
			top = (struct pos){ n_text - 1, text[n_text - 1].last, 0 };
			selected = -1;
		}
		break;
	case 'm': keep_page(); break;
	case 'r':
		if (page_post)
			message("This page came from a form, send that again");
		else {
			int para = n_text ? number_of(top) : 0, r = top.row;
			free(go_url);
			free(go_post);
			go_post = NULL;
			go_url = strdup(page_url);
			go_back = 1;
			go_para = para;
			go_row = r;
		}
		break;
	case '#': numbers = !numbers; top.row = 0; break;
	case 's': go("about:start", NULL); break;
	case '?': go("about:help", NULL); break;
	case 'x': case 'C' - 64: escape(); break;
	case 'L' - 64: resized = 1; break;
	case 'q': quit = 1; break;
	default:
		if (c >= '1' && c <= '9') {
			char s[2] = { c, 0 };
			begin_input('#', "Link:", s);
		}
	}
}

static void key(int c)
{
	static int state, number;
	static char utf[4];
	static int have, need;

	if (c < 0) {		/* nothing came after Esc */
		if (state == 1)
			escape();
		state = 0;
		return;
	}
	if (state == 1) {
		state = c == '[' || c == 'O' ? 2 : 0;
		number = 0;
		return;
	}
	if (state == 2) {
		if (c >= '0' && c <= '9') {
			number = (number * 10 + c - '0') % 1000;
			return;
		}
		if (c == ';' || c == '[')
			return;
		state = 0;
		if (mode) {
			if (c == 'C')
				in_pos = after(in_pos);
			else if (c == 'D')
				in_pos = before(in_pos);
			else if (c == 'H' || (c == '~' && (number == 1 || number == 7)))
				in_pos = 0;
			else if (c == 'F' || (c == '~' && (number == 4 || number == 8)))
				in_pos = in_len;
			else if (c == '~' && number == 3 && in_pos < in_len)
				erase(in_pos, after(in_pos));
			return;
		}
		*note = 0;
		if (c == 'A')
			scroll(-1);
		else if (c == 'B')
			scroll(1);
		else if (c == 'C')
			step(1);
		else if (c == 'D')
			step(-1);
		else if (c == 'H' || (c == '~' && (number == 1 || number == 7)))
			browse('t');
		else if (c == 'F' || (c == '~' && (number == 4 || number == 8)))
			browse('e');
		else if (c == '~' && number == 5)
			scroll(3 - rows);
		else if (c == '~' && number == 6)
			scroll(rows - 3);
		return;
	}
	if (c == 27) {
		state = 1;
		return;
	}
	if (!mode) {
		if (c < 0x80)
			browse(c);
		return;
	}
	if (c >= 0x80) {
		if (c >= 0xc0) {
			have = 0;
			need = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
		}
		if (have < need)
			utf[have++] = c;
		if (have && have == need) {
			unsigned cp;
			char whole[5] = "";
			memcpy(whole, utf, have);
			if (decode(whole, &cp) == have && cp >= 0xa0)
				insert(whole, have);
			have = need = 0;
		}
		return;
	}
	have = need = 0;
	switch (c) {
	case '\r': case '\n': enter(); break;
	case 8: case 127:
		if (in_pos)
			erase(before(in_pos), in_pos);
		else if (!in_len)
			escape();
		break;
	case 'A' - 64: in_pos = 0; break;
	case 'E' - 64: in_pos = in_len; break;
	case 'K' - 64: erase(in_pos, in_len); break;
	case 'U' - 64: erase(0, in_pos); break;
	case 'L' - 64: resized = 1; break;
	case 'C' - 64: escape(); break;
	default:
		if (c >= ' ')
			insert((char[]){ c }, 1);
	}
}

/* Reads what was typed, and draws if there was something. */
static void poll_keys(int wait)
{
	char buf[256];
	struct pollfd p = { 0, POLLIN, 0 };
	int any = 0, last = 0;
	if (dump)
		return;
	while (!quit && poll(&p, 1, last == 27 ? 50 : wait) > 0) {
		int n = read(0, buf, sizeof buf);
		if (n <= 0) {
			quit = 1;
			break;
		}
		for (int i = 0; i < n && !quit; i++)
			key((unsigned char)buf[i]);
		last = buf[n - 1];
		any = 1;
		wait = 0;
	}
	if (last == 27)
		key(-1);
	if (any || resized)
		draw();
}

static void on_signal(int s)
{
	if (s == SIGWINCH)
		resized = 1;
	else
		quit = 1;
}

static int print_page(void)
{
	struct pos p = { 0, 0, 0 };
	if (load()) {
		fprintf(stderr, "web: %s\n", note);
		return 1;
	}
	do {
		struct para *q = at(p);
		lay_out(q);
		if (q->gap)
			putchar('\n');
		for (int r = 0; r < n_rows; r++)
			printf("%.*s\n", paint(buf, sizeof buf, q, r, 0), buf);
	} while (next(&p));
	return page_status >= 400;
}

int main(int argc, char **argv)
{
	const char *home = getenv("HOME");
	struct sigaction sa = { .sa_handler = on_signal };

	dump = argc > 1 && !strcmp(argv[1], "-d");
	if (argc > 2 + dump || (dump && argc < 3) || (argc > 1 && !dump && *argv[1] == '-')) {
		fprintf(stderr, "web              the first page, ? shows the keys\n"
			"web ADDRESS      a page, or a file with / at the start\n"
			"web \"WORDS\"      searches\n"
			"web -d ADDRESS   prints the text of a page\n");
		return 1;
	}
	if (!dump && (tcgetattr(0, &saved_tio) || !isatty(1))) {
		fprintf(stderr, "web: needs a terminal, or -d\n");
		return 1;
	}
	snprintf(bookmarks, sizeof bookmarks, "%s/.web", home && *home ? home : "/root");
	signal(SIGPIPE, SIG_IGN);
	cell = mmap(NULL, BLOCK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	of = mmap(NULL, BLOCK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	start_of = of + CELLS;
	if ((void *)cell == MAP_FAILED || (void *)of == MAP_FAILED || curl_global_init(CURL_GLOBAL_DEFAULT) || !set_up()) {
		fprintf(stderr, "web: not enough memory\n");
		return 1;
	}
	if (dump) {
		struct winsize ws;
		cols = !ioctl(1, TIOCGWINSZ, &ws) && ws.ws_col >= 20 && ws.ws_col <= COLS ? ws.ws_col : 80;
		numbers = 0;
		go_typed(argv[2]);
		if (!go_url) {
			fprintf(stderr, "web: %s\n", note);
			return 1;
		}
		return print_page();
	}
	sigaction(SIGWINCH, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	start_screen();
	own_page("about:start");
	if (argc > 1)
		go_typed(argv[1]);
	while (!quit) {
		if (go_url) {
			load();
			continue;
		}
		draw();
		poll_keys(-1);
	}
	end_screen();
	curl_easy_cleanup(curl);
	return 0;
}
