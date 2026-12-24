/* irc: a small IRC client for the T-Deck. See docs/design/specs/2026-12-24-irc-design.md */
#define _GNU_SOURCE
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __XTENSA__
#include <mbedtls/pem.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#endif

#define WINDOWS 10
#define TEXT 8192	/* of each window */
#define NAME 64
#define SPEAKERS 12	/* names that Tab knows */
#define INPUT 1024
#define HISTORY 16
#define ROWS 100
#define CHUNK 400	/* of one message, the server adds our address */

struct window {
	char name[NAME], key[NAME];
	char *text;		/* style, length of the name + 1, line, NUL; and so on */
	int used, scroll, news, users;
	char speakers[SPEAKERS][32];
};

static struct window win[WINDOWS];
static int windows, cur;

static char host[128] = "irc.libera.chat", nick[NAME], want_nick[NAME], password[256];
static int port, plain;

static CURL *curl;
static curl_socket_t sock = CURL_SOCKET_BAD;
static int registered, sasl_ok, names_wanted;
static long last_rx, retry_at, last_ctcp;
static int pinged, retry_wait = 5;
static char line_in[2048];
static int line_len;

static char input[INPUT], history[HISTORY][INPUT / 2];
static int in_len, in_pos, hist_n, hist_at;

static struct termios saved_tio;
static int raw_mode, rows = 23, cols = 53;
static unsigned shown[ROWS];
static volatile sig_atomic_t resized = 1, quit;

static long now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

/* ---- text ---- */

/* One character of UTF-8; returns its bytes, or 0 if it is damaged. */
static int decode(const char *s, unsigned *cp)
{
	const unsigned char *p = (const unsigned char *)s;
	int n = *p < 0x80 ? 1 : (*p & 0xe0) == 0xc0 ? 2 : (*p & 0xf0) == 0xe0 ? 3 : (*p & 0xf8) == 0xf0 ? 4 : 0;
	static const unsigned least[] = { 0, 0, 0x80, 0x800, 0x10000 };
	if (!n)
		return 0;
	*cp = n == 1 ? *p : *p & (0x7f >> n);
	for (int i = 1; i < n; i++) {
		if ((p[i] & 0xc0) != 0x80)
			return 0;
		*cp = *cp << 6 | (p[i] & 0x3f);
	}
	return *cp < least[n] || *cp > 0x10ffff || (*cp >= 0xd800 && *cp < 0xe000) ? 0 : n;
}

static int width(unsigned c)
{
	if ((c >= 0x300 && c < 0x370) || (c >= 0xfe00 && c < 0xfe10) || c == 0x200d)
		return 0;
	return (c >= 0x1100 && c < 0x1160) || (c >= 0x2e80 && c < 0xa4d0) || (c >= 0xac00 && c < 0xd7a4)
		|| (c >= 0xf900 && c < 0xfb00) || (c >= 0xfe30 && c < 0xfe70) || (c >= 0xff00 && c < 0xff61)
		|| (c >= 0x1f300 && c < 0x1f650) || (c >= 0x1f900 && c < 0x1fa00) || (c >= 0x20000 && c < 0x40000) ? 2 : 1;
}

/* Text from outside: no control characters, no colours, valid UTF-8. */
static void clean(char *to, int size, const char *s)
{
	char *end = to + size - 5;
	while (*s && to < end) {
		unsigned c;
		int n = decode(s, &c);
		if (!n) {	/* most likely Latin-1 */
			c = (unsigned char)*s++;
			if (c >= 0xa0) {
				*to++ = 0xc0 | c >> 6;
				*to++ = 0x80 | (c & 0x3f);
			}
			continue;
		}
		if (c == 3) {	/* colour: up to 2 digits, comma, up to 2 digits */
			int d = 0;
			for (s++; d < 2 && *s >= '0' && *s <= '9'; d++)
				s++;
			if (d && *s == ',' && s[1] >= '0' && s[1] <= '9')
				for (s++, d = 0; d < 2 && *s >= '0' && *s <= '9'; d++)
					s++;
			continue;
		}
		if (c == '\t')
			*to++ = ' ';
		else if (c >= 0x20 && !(c >= 0x7f && c < 0xa0) && !(c >= 0x200b && c < 0x2010 && c != 0x200d)
			 && !(c >= 0x2028 && c < 0x202f) && !(c >= 0x2060 && c < 0x2070) && c != 0xfeff) {
			memcpy(to, s, n);
			to += n;
		}
		s += n;
	}
	*to = 0;
}

static void copy(char *to, const char *from, int size)
{
	snprintf(to, size, "%s", from);
}

/* IRC counts {}|~ as the small letters of []\^ */
static int fold(int c)
{
	return c >= 'A' && c <= '^' ? c + 32 : c;
}

static int same(const char *a, const char *b)
{
	while (*a && fold((unsigned char)*a) == fold((unsigned char)*b))
		a++, b++;
	return fold((unsigned char)*a) == fold((unsigned char)*b);
}

static int is_channel(const char *s)
{
	return *s && strchr("#&+!", *s);
}

/* Is our name in there as a word? */
static int mentions(const char *s)
{
	int n = strlen(nick);
	for (const char *p = s; n && *p; p++) {
		int i = 0;
		while (i < n && p[i] && fold((unsigned char)p[i]) == fold((unsigned char)nick[i]))
			i++;
		if (i == n && (p == s || !strchr("abcdefghijklmnopqrstuvwxyz0123456789_-{}|", fold((unsigned char)p[-1])))
		    && (!p[n] || !strchr("abcdefghijklmnopqrstuvwxyz0123456789_-{}|", fold((unsigned char)p[n]))))
			return 1;
	}
	return 0;
}

/* ---- windows ---- */

static struct window *find(const char *name)
{
	for (int i = 1; i < windows; i++)
		if (same(win[i].name, name))
			return &win[i];
	return NULL;
}

/* The window of that name, a new one if needed; the first one if there is no room. */
static struct window *open_window(const char *name)
{
	struct window *w = find(name);
	if (w)
		return w;
	if (windows == WINDOWS || !(w = &win[windows], w->text = malloc(TEXT)))
		return &win[0];
	char *text = w->text;
	memset(w, 0, sizeof *w);
	w->text = text;
	copy(w->name, name, NAME);
	windows++;
	return w;
}

static void close_window(struct window *w)
{
	int i = w - win;
	if (i < 1)
		return;
	free(w->text);
	memmove(w, w + 1, (--windows - i) * sizeof *w);
	if (cur > i || cur == windows)
		cur--;
	win[cur].news = 0;
}

/* Row number 'want' of a line on the screen; returns how many rows it has. */
static int wrap(const char *s, int want, const char **start, int *len)
{
	int n = 0;
	do {
		int room = cols - (n ? 2 : 0), used = 0;
		const char *p = s, *blank = NULL;
		while (*p) {
			unsigned c;
			int b = decode(p, &c), w;
			if (!b)
				b = 1, c = '?';
			w = width(c);
			if (used + w > room)
				break;
			if (c == ' ')
				blank = p;
			used += w;
			p += b;
		}
		if (p == s && *p)	/* a display of one column */
			p++;
		/* not after the time, where the next word is a long address */
		if (*p && *p != ' ' && blank && blank > s + (n ? 0 : 6))
			p = blank;
		if (n == want) {
			*start = s;
			*len = p - s;
		}
		n++;
		s = *p == ' ' ? p + 1 : p;
	} while (*s);
	return n;
}

/* style: m message, o our own, i information, e error, h with our name in it */
static void add(struct window *w, int style, const char *who, const char *text)
{
	char line[1400], stamp[8] = "--:--";
	time_t t = time(NULL);
	struct tm *tm = localtime(&t);
	if (tm && tm->tm_year > 120)
		strftime(stamp, sizeof stamp, "%H:%M", tm);
	int n = snprintf(line, sizeof line, "%c%c%s %.60s%s%s", style, (int)(who ? strnlen(who, 60) : 0) + 1, stamp,
			 who ? who : "", who ? ": " : "", text) + 1;
	if (n > (int)sizeof line)
		n = sizeof line;
	while (w->used + n > TEXT) {
		int first = strlen(w->text) + 1;
		memmove(w->text, w->text + first, w->used -= first);
	}
	memcpy(w->text + w->used, line, n);
	w->used += n;
	if (w->scroll) {	/* what is being read stays where it is */
		const char *s;
		int l;
		w->scroll += wrap(line + 2, -1, &s, &l);
	}
	if (w != &win[cur]) {
		int news = style == 'h' ? 3 : style == 'm' ? 2 : style == 'e' ? 1 : 0;
		if (news > w->news)
			w->news = news;
	}
}

__attribute__((format(printf, 3, 4)))
static void say(struct window *w, int style, const char *format, ...)
{
	char text[1200];
	va_list ap;
	va_start(ap, format);
	vsnprintf(text, sizeof text, format, ap);
	va_end(ap);
	add(w, style, NULL, text);
}

static void spoke(struct window *w, const char *who)
{
	int i = 0;
	while (i < SPEAKERS - 1 && !same(w->speakers[i], who))
		i++;
	memmove(w->speakers[1], w->speakers[0], i * sizeof w->speakers[0]);
	copy(w->speakers[0], who, sizeof w->speakers[0]);
}

/* ---- screen ---- */

static char out[4096];
static int out_len;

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
	unsigned h = 2166136261u;
	char head[24];
	for (int i = 0; i < n; i++)
		h = (h ^ (unsigned char)s[i]) * 16777619u;
	if (y >= ROWS || shown[y] == h)
		return;
	shown[y] = h;
	put(head, sprintf(head, "\033[%d;1H\033[0m\033[K", y + 1));
	put(s, n);
	put("\033[0m", 4);	/* not \033[K here, it takes the last character of a full row */
}

static void draw_text(struct window *w, int height)
{
	const char *start, *line;
	char buf[1600];
	int len, total = 0, y, pos;

	for (pos = 0; pos < w->used; pos += strlen(w->text + pos) + 1)
		total += wrap(w->text + pos + 2, -1, &start, &len);
	if (w->scroll > total - height)
		w->scroll = total > height ? total - height : 0;
	y = height - total + w->scroll;		/* of the first line, may be above */
	if (total < height)
		y = 0;
	for (int i = total; i < height; i++)
		row(i, "", 0);
	for (pos = 0; pos < w->used && y < height; pos += strlen(line) + 1) {
		line = w->text + pos;
		int n = wrap(line + 2, -1, &start, &len);
		for (int i = 0; i < n; i++, y++) {
			if (y < 0 || y >= height)
				continue;
			wrap(line + 2, i, &start, &len);
			const char *color = *line == 'h' ? "\033[1;33m" : *line == 'e' ? "\033[31m" : *line == 'i' ? "\033[36m" : "";
			int who = line[1] - 1, b;
			if (i == 0 && who && len > 6 + who)
				b = sprintf(buf, "\033[36m%.6s%s%.*s\033[0m%s%.*s", start, *line == 'o' ? "\033[1;36m" : "\033[1;32m",
					    who, start + 6, color, len - 6 - who, start + 6 + who);
			else if (i == 0 && len >= 6)
				b = sprintf(buf, "\033[36m%.6s%s%.*s", start, color, len - 6, start + 6);
			else
				b = sprintf(buf, "%s%s%.*s", color, i ? "  " : "", len, start);
			row(y, buf, b);
		}
	}
}

static void draw(void)
{
	char buf[ROWS * 16], text[INPUT + 32];
	struct window *w = &win[cur];
	int n, used, from;
	unsigned c;

	if (!raw_mode)
		return;
	if (resized) {
		struct winsize ws;
		resized = 0;
		if (!ioctl(1, TIOCGWINSZ, &ws) && ws.ws_row && ws.ws_col)
			rows = ws.ws_row, cols = ws.ws_col;
		rows = rows < 4 ? 4 : rows > ROWS ? ROWS : rows;
		cols = cols < 20 ? 20 : cols > 250 ? 250 : cols;
		memset(shown, 0, sizeof shown);
		put("\033[0m\033[2J", 8);
	}
	put("\033[?25l", 6);
	draw_text(w, rows - 2);

	n = snprintf(text, sizeof text, " %s %d/%d%s%s", w->name, cur + 1, windows,
		     sock == CURL_SOCKET_BAD ? " offline" : registered ? "" : " ...", w->scroll ? " (below: more)" : "");
	for (int i = 0; i < windows; i++)
		if (win[i].news && i != cur && n < (int)sizeof text - NAME - 16)
			n += sprintf(text + n, " %s%d:%.63s", win[i].news == 3 ? "!" : "", i + 1, win[i].name);
	for (n = used = 0; text[n]; n += from) {
		if (!(from = decode(text + n, &c)))
			from = 1, c = '?';
		if (used + width(c) > cols)
			break;
		used += width(c);
	}
	row(rows - 2, buf, sprintf(buf, "\033[7m%.*s%*s", n, text, cols - used, ""));

	/* the part of the input with the cursor in it */
	used = 0;
	for (from = in_pos; from > 0;) {
		int p = from - 1;
		while (p > 0 && (input[p] & 0xc0) == 0x80)
			p--;
		if (!decode(input + p, &c))
			c = '?';
		if (used + width(c) > cols - 3)
			break;
		used += width(c);
		from = p;
	}
	int at = used;
	for (n = in_pos; n < in_len;) {
		int b = decode(input + n, &c);
		if (!b)
			b = 1, c = '?';
		if (used + width(c) > cols - 3)
			break;
		used += width(c);
		n += b;
	}
	row(rows - 1, buf, snprintf(buf, sizeof buf, "\033[1m>\033[0m %.*s", n - from, input + from));
	put(buf, sprintf(buf, "\033[%d;%dH\033[?25h", rows, at + 3));
	flush();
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

/* ---- connection ---- */

static void drop(const char *why)
{
	if (sock == CURL_SOCKET_BAD && !curl)
		return;
	if (curl)
		curl_easy_cleanup(curl);
	curl = NULL;
	sock = CURL_SOCKET_BAD;
	registered = 0;
	if (quit)
		return;
	retry_at = now() + retry_wait;
	say(&win[0], 'e', "%s, again in %d seconds", why, retry_wait);
	if (cur)
		say(&win[cur], 'e', "%s, again in %d seconds", why, retry_wait);
	retry_wait = retry_wait * 2 > 120 ? 120 : retry_wait * 2;
}

__attribute__((format(printf, 1, 2)))
static int transmit(const char *format, ...)
{
	char line[1200];
	va_list ap;
	va_start(ap, format);
	int n = vsnprintf(line, sizeof line - 2, format, ap), done = 0;
	va_end(ap);
	if (sock == CURL_SOCKET_BAD)
		return 0;
	if (n > (int)sizeof line - 3)
		n = sizeof line - 3;
	/* never two commands in one */
	n = strcspn(line, "\r\n") < (size_t)n ? (int)strcspn(line, "\r\n") : n;
	line[n++] = '\r';
	line[n++] = '\n';
	for (long limit = now() + 15; done < n;) {
		size_t sent = 0;
		CURLcode code = curl_easy_send(curl, line + done, n - done, &sent);
		done += sent;
		if (code == CURLE_AGAIN && now() < limit) {
			struct pollfd p = { sock, POLLOUT, 0 };
			poll(&p, 1, 1000);
		} else if (code) {
			drop("Connection lost");
			return 0;
		}
	}
	return 1;
}

static void poll_keys(int wait);

static int while_connecting(void *p, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
	(void)p, (void)a, (void)b, (void)c, (void)d;
	poll_keys(0);
	return quit;
}

static void join(struct window *w)
{
	transmit("JOIN %s%s%s", w->name, *w->key ? " " : "", w->key);
}

#ifdef __XTENSA__
/* The certificates one by one. mbedTLS would read the whole file into one piece of
   memory, for which it needs a free block of 64 KB. */
static mbedtls_x509_crt trusted;
static mbedtls_ssl_config *tls;

static CURLcode load_certificates(CURL *c, void *config, void *path)
{
	static char pem[8192];
	int n = 0, inside = 0, loaded = 0;
	FILE *f = fopen(path, "r");
	(void)c;
	if (!f)
		return CURLE_SSL_CACERT_BADFILE;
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
		loaded += end && !error;
		n = inside = 0;
	}
	fclose(f);
	if (!loaded)
		return CURLE_SSL_CACERT_BADFILE;
	tls = config;
	mbedtls_ssl_conf_ca_chain(tls, &trusted, NULL);
	return CURLE_OK;
}
#endif

static void dial(void)
{
	char url[200], error[CURL_ERROR_SIZE] = "";
	const char *ca = getenv("CURL_CA_BUNDLE");

	say(&win[0], 'i', "Connecting to %s, port %d%s", host, port, plain ? ", NOT encrypted" : "");
	draw();
	retry_at = 0;
	if (!(curl = curl_easy_init())) {
		curl = NULL;
		retry_at = now() + 30;
		return;
	}
	snprintf(url, sizeof url, "%s://%s:%d", plain ? "http" : "https", host, port);
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 1L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 40L);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_PROXY, "");
	curl_easy_setopt(curl, CURLOPT_SSL_ENABLE_ALPN, 0L);
	curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, while_connecting);
#ifdef __XTENSA__
	if (!ca || !*ca)
		ca = "/usr/share/ca-certificates/ca-bundle.crt";
	mbedtls_x509_crt_init(&trusted);
	tls = NULL;
	curl_easy_setopt(curl, CURLOPT_CAINFO, NULL);
	curl_easy_setopt(curl, CURLOPT_SSL_CTX_FUNCTION, load_certificates);
	curl_easy_setopt(curl, CURLOPT_SSL_CTX_DATA, (void *)ca);
#else
	if (ca && *ca)
		curl_easy_setopt(curl, CURLOPT_CAINFO, ca);
#endif
	CURLcode code = curl_easy_perform(curl);
#ifdef __XTENSA__
	/* they are not needed any more */
	if (!code && tls)
		mbedtls_ssl_conf_ca_chain(tls, NULL, NULL);
	mbedtls_x509_crt_free(&trusted);
#endif
	if (!code)
		code = curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &sock);
	/* the buffer for errors ends with this function */
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, NULL);
	if (code || sock == CURL_SOCKET_BAD) {
		char why[200];
		clean(why, sizeof why, *error ? error : curl_easy_strerror(code));
		drop(why);
		return;
	}
	last_rx = now();
	pinged = line_len = sasl_ok = 0;
	copy(nick, want_nick, NAME);
	if (*password && plain)
		say(&win[0], 'e', "The password is not sent, the connection is not encrypted");
	else if (*password)
		transmit("CAP REQ :sasl");
	transmit("NICK %s", nick);
	transmit("USER %s 0 * :%s", want_nick, want_nick);
}

static void send_password(void)
{
	static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	unsigned char in[NAME + 260] = "";
	char b64[480];	/* the limit is 400 for one line, longer ones are not possible */
	int a = strlen(want_nick), p = strlen(password), n = 0, len = a + p + 2;
	memcpy(in + 1, want_nick, a);
	memcpy(in + 2 + a, password, p);
	for (int i = 0; i < len; i += 3) {
		unsigned v = in[i] << 16 | (i + 1 < len ? in[i + 1] : 0) << 8 | (i + 2 < len ? in[i + 2] : 0);
		b64[n++] = digits[v >> 18];
		b64[n++] = digits[v >> 12 & 63];
		b64[n++] = i + 1 < len ? digits[v >> 6 & 63] : '=';
		b64[n++] = i + 2 < len ? digits[v & 63] : '=';
	}
	b64[n] = 0;
	transmit("AUTHENTICATE %s", b64);
	if (n == 400)
		transmit("AUTHENTICATE +");
}

static void message(const char *who, const char *to, char *text, int notice, int server)
{
	char body[1100], name[NAME];
	int own = same(who, nick), action = 0;
	/* @#channel and +#channel are for a part of the channel */
	const char *channel = to + strspn(to, "@+%~&");
	if (!is_channel(to) && is_channel(channel))
		to = channel;

	if (*text == 1) {
		char *end = strchr(++text, 1);
		if (end)
			*end = 0;
		if (!strncasecmp(text, "ACTION ", 7)) {
			action = 1;
			text += 7;
		} else {
			if (notice || own || now() < last_ctcp + 3)
				return;
			last_ctcp = now();
			if (!strcasecmp(text, "VERSION"))
				transmit("NOTICE %s :\001VERSION irc of T-Linux\001", who);
			else if (!strncasecmp(text, "PING ", 5))
				transmit("NOTICE %s :\001PING %.100s\001", who, text + 5);
			return;
		}
	}
	clean(body, sizeof body, text);
	clean(name, sizeof name, is_channel(to) || own ? to : who);
	struct window *w = server || *to == '$' || (!is_channel(to) && !same(to, nick) && !own) ? &win[0]
		: notice ? find(name) : open_window(name);
	if (!w)
		w = &win[0];
	int style = own ? 'o' : notice ? 'm' : mentions(body) || !is_channel(to) ? 'h' : 'm';
	if (style == 'h' && (is_channel(to) || w != &win[cur]))
		put("\a", 1);
	if (style == 'h' && w == &win[cur] && !is_channel(to))
		style = 'm';	/* a talk in its window needs no colour */
	char sender[NAME];
	clean(sender, sizeof sender, who);
	if (action) {
		say(w, style, "* %s %s", sender, body);
	} else
		add(w, style, sender, body);
	if (!server && !own)
		spoke(w, sender);
}

static void handle(char *line)
{
	char *arg[16], *who = "", *command, text[1100];
	int n = 0, server = 1;

	if (*line == '@') {
		line += strcspn(line, " ");
		line += strspn(line, " ");
	}
	if (*line == ':') {
		who = line + 1;
		line += strcspn(line, " ");
		if (*line)
			*line++ = 0;
		line += strspn(line, " ");
		server = !strchr(who, '!');
		who[strcspn(who, "!")] = 0;
	}
	command = line;
	line += strcspn(line, " ");
	while (*line) {
		*line++ = 0;
		line += strspn(line, " ");
		if (*line == ':' || n == 14) {
			arg[n++] = line + (*line == ':');
			break;
		}
		if (*line)
			arg[n++] = line;
		line += strcspn(line, " ");
	}
	for (int i = n; i < 16; i++)
		arg[i] = "";
	int code = strlen(command) == 3 && strspn(command, "0123456789") == 3 ? atoi(command) : 0;
	int own = *nick && same(who, nick);
	clean(text, sizeof text, n ? arg[n - 1] : "");
	struct window *w;

	if (!strcmp(command, "PING")) {
		transmit("PONG :%s", arg[0]);
	} else if (!strcmp(command, "PONG")) {
	} else if (!strcmp(command, "PRIVMSG") || !strcmp(command, "NOTICE")) {
		if (n > 1)
			message(who, arg[0], arg[1], *command == 'N', server);
	} else if (!strcmp(command, "CAP")) {
		if (!strcmp(arg[1], "ACK") && strstr(arg[2], "sasl"))
			transmit("AUTHENTICATE PLAIN");
		else if (!strcmp(arg[1], "NAK"))
			transmit("CAP END");
	} else if (!strcmp(command, "AUTHENTICATE")) {
		/* only what was asked for: an unencrypted connection never sends it */
		if (!strcmp(arg[0], "+") && !plain && *password && !registered)
			send_password();
	} else if (code == 900) {
		say(&win[0], 'i', "%s", text);
	} else if (code == 903 || code == 907) {
		sasl_ok = 1;
		transmit("CAP END");
	} else if (code == 902 || code == 904 || code == 905 || code == 906 || code == 908) {
		if (code != 908) {
			say(&win[0], 'e', "The server refused the password: %s", text);
			sasl_ok = -1;
			transmit("CAP END");
		}
	} else if (code == 1) {
		registered = 1;
		retry_wait = 5;
		clean(nick, NAME, arg[0]);
		say(&win[0], 'i', "%s", text);
		if (*password && !plain && !sasl_ok)
			transmit("PRIVMSG NickServ :IDENTIFY %s", password);
		for (int i = 1; i < windows; i++)
			if (is_channel(win[i].name))
				join(&win[i]);
	} else if (code == 433 && !registered) {
		if (strlen(nick) < 30) {
			strcat(nick, "_");
			say(&win[0], 'e', "The name is taken, trying %s", nick);
			transmit("NICK %s", nick);
		}
	} else if (!strcmp(command, "JOIN")) {
		if (own) {
			clean(text, sizeof text, arg[0]);
			w = open_window(text);
			w->users = 0;
			say(w, 'i', "You are in %s", text);
		}
	} else if (!strcmp(command, "PART")) {
		if (own && (w = find(arg[0])))
			close_window(w);
	} else if (!strcmp(command, "KICK")) {
		char victim[NAME];
		clean(victim, sizeof victim, arg[1]);
		if ((w = find(arg[0])))
			say(w, same(victim, nick) ? 'e' : 'i', "%s was removed by %s: %s", victim, who, n > 2 ? text : "");
	} else if (!strcmp(command, "QUIT")) {
		if ((w = find(who)))
			say(w, 'i', "%s has left: %s", w->name, text);
	} else if (!strcmp(command, "NICK")) {
		if (own) {
			copy(nick, text, NAME);
			copy(want_nick, text, NAME);
			say(&win[cur], 'i', "You are %s now", nick);
		} else if ((w = find(who)) && !find(text)) {
			say(w, 'i', "%s is %s now", w->name, text);
			copy(w->name, text, NAME);
		}
	} else if (!strcmp(command, "TOPIC") || code == 332) {
		if ((w = find(arg[code ? 1 : 0])))
			say(w, 'i', "Topic: %s", text);
	} else if (code == 353) {
		if ((w = find(arg[2])))
			for (const char *p = text; *(p += strspn(p, " ")); p += strcspn(p, " "))
				w->users++;
		if (w && names_wanted)
			say(w, 'i', "%s", text);
	} else if (code == 366) {
		if ((w = find(arg[1])) && w->users)
			say(w, 'i', "%d users", w->users);
		if (w)
			w->users = 0;
		names_wanted = 0;
	} else if (!strcmp(command, "MODE") || code == 333 || code == 329 || code == 328 || code == 396) {
	} else if (!strcmp(command, "ERROR")) {
		say(&win[0], 'e', "%s", text);
	} else if (code) {
		char all[1100] = "";
		int len = 0;
		w = n > 1 ? find(arg[1]) : NULL;
		for (int i = w ? 2 : 1; i < n && len < (int)sizeof all - 1; i++)
			len += snprintf(all + len, sizeof all - len, "%s%s", len ? " " : "", arg[i]);
		clean(text, sizeof text, all);
		int error = code >= 400 && code < 600 && code != 422;
		/* the answer to /whois and the like belongs where it was asked */
		if (!w)
			w = error || (code >= 301 && code < 370) || code == 671 ? &win[cur] : &win[0];
		say(w, error ? 'e' : 'i', "%s", text);
	}
}

static void receive(void)
{
	char buf[2048];
	while (sock != CURL_SOCKET_BAD) {
		size_t n = 0;
		CURLcode code = curl_easy_recv(curl, buf, sizeof buf, &n);
		if (code == CURLE_AGAIN)
			return;
		if (code || !n) {
			drop("Connection lost");
			return;
		}
		last_rx = now();
		pinged = 0;
		for (size_t i = 0; i < n && sock != CURL_SOCKET_BAD; i++) {
			if (buf[i] != '\n' && buf[i] != '\r') {
				if (buf[i] && line_len < (int)sizeof line_in - 1)
					line_in[line_len++] = buf[i];
			} else if (line_len) {
				line_in[line_len] = 0;
				line_len = 0;
				handle(line_in);
			}
		}
	}
}

/* ---- input ---- */

static void talk(struct window *w, const char *to, const char *text, int action)
{
	char part[CHUNK + 1];
	while (*text) {
		int n = strlen(text);
		if (n > CHUNK) {
			n = CHUNK;
			while (n > CHUNK / 2 && text[n] != ' ')
				n--;
			if (text[n] != ' ')
				for (n = CHUNK; n > 1 && (text[n] & 0xc0) == 0x80;)
					n--;
		}
		memcpy(part, text, n);
		part[n] = 0;
		if (!transmit(action ? "PRIVMSG %s :\001ACTION %s\001" : "PRIVMSG %s :%s", to, part)) {
			say(&win[cur], 'e', "Not connected, this was not sent: %.300s", text);
			return;
		}
		if (action)
			say(w, 'o', "* %s %s", nick, part);
		else
			add(w, 'o', nick, part);
		text += n;
		text += strspn(text, " ");
	}
}

static void show_window(int i)
{
	if (i < 0 || i >= windows)
		return;
	cur = i;
	win[i].news = 0;
}

static void command(char *s)
{
	static const char *const help[] = {
		"/join #channel [key]   /part   /close",
		"/msg name text   /query name   /me text",
		"/nick name   /names   /topic [text]   /whois name",
		"/raw line for the server   /quit",
		"Up and down: scroll. Left and right with an empty",
		"line: other window. Tab: completes a name, or goes",
		"to the window with news. Ctrl+P: older input.",
	};
	struct window *w = &win[cur];
	char *arg = s + strcspn(s, " ");
	if (*arg)
		*arg++ = 0;
	arg += strspn(arg, " ");
	char *rest = arg + strcspn(arg, " ");	/* after the first word */
	int len = rest - arg;
	rest += strspn(rest, " ");
	char first[NAME];
	snprintf(first, sizeof first, "%.*s", len, arg);

	if (!strcasecmp(s, "help")) {
		for (unsigned i = 0; i < sizeof help / sizeof *help; i++)
			say(w, 'i', "%s", help[i]);
	} else if (!strcasecmp(s, "quit")) {
		transmit("QUIT :%s", arg);
		quit = 1;
	} else if (!strcasecmp(s, "join") || !strcasecmp(s, "j")) {
		char name[NAME];
		if (!*first || strchr(first, ',')) {
			say(w, 'e', "/join #channel");
			return;
		}
		snprintf(name, sizeof name, "%s%.62s", is_channel(first) ? "" : "#", first);
		struct window *to = open_window(name);
		if (to == &win[0]) {
			say(w, 'e', "Too many windows, /close one");
			return;
		}
		copy(to->key, rest, NAME);
		show_window(to - win);
		if (registered)
			join(to);
	} else if (!strcasecmp(s, "part") || !strcasecmp(s, "close")) {
		if (cur && is_channel(w->name) && registered)
			transmit("PART %s", w->name);
		close_window(w);
	} else if (!strcasecmp(s, "query") || !strcasecmp(s, "q")) {
		if (*first)
			show_window(open_window(first) - win);
	} else if (!strcasecmp(s, "msg") || !strcasecmp(s, "m")) {
		if (*rest) {
			/* a password for NickServ does not stay on the screen */
			if (!strcasecmp(first, "NickServ"))
				say(w, transmit("PRIVMSG %s :%s", first, rest) ? 'i' : 'e', "to %s", first);
			else
				talk(open_window(first), first, rest, 0);
		}
	} else if (!strcasecmp(s, "me")) {
		if (cur && *arg)
			talk(w, w->name, arg, 1);
	} else if (!strcasecmp(s, "nick")) {
		if (*first && registered)
			transmit("NICK %s", first);
		else if (*first)
			copy(want_nick, first, NAME);
	} else if (!strcasecmp(s, "names")) {
		names_wanted = 1;
		w->users = 0;
		transmit("NAMES %s", w->name);
	} else if (!strcasecmp(s, "topic")) {
		transmit(*arg ? "TOPIC %s :%s" : "TOPIC %s", w->name, arg);
	} else if (!strcasecmp(s, "whois")) {
		transmit("WHOIS %s", *first ? first : w->name);
	} else if (!strcasecmp(s, "raw")) {
		transmit("%s", arg);
	} else
		say(w, 'e', "/%s: unknown, see /help", s);
}

static void enter(void)
{
	char line[INPUT];
	copy(line, input, sizeof line);
	in_len = in_pos = 0;
	*input = 0;
	win[cur].scroll = 0;
	if (!*line)
		return;
	/* no passwords in there */
	if (strncasecmp(line, "/msg nickserv", 13) && strncasecmp(line, "/m nickserv", 11)) {
		memmove(history[1], history[0], sizeof history - sizeof history[0]);
		copy(history[0], line, sizeof history[0]);
		if (hist_n < HISTORY)
			hist_n++;
	}
	hist_at = -1;
	if (*line == '/' && line[1] != '/')
		command(line + 1);
	else if (cur)
		talk(&win[cur], win[cur].name, line + (*line == '/'), 0);
	else
		say(&win[0], 'e', "This is the window of the server. /join #channel, or /help");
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

static void recall(int step)
{
	int at = hist_at + step;
	if (at < -1 || at >= hist_n)
		return;
	hist_at = at;
	copy(input, at < 0 ? "" : history[at], INPUT);
	in_len = in_pos = strlen(input);
}

static void tab(void)
{
	if (!in_len) {		/* the most important news first */
		int best = -1;
		for (int i = 0; i < windows; i++)
			if (win[i].news && (best < 0 || win[i].news > win[best].news))
				best = i;
		show_window(best < 0 ? (cur + 1) % windows : best);
		return;
	}
	int from = in_pos;
	while (from > 0 && input[from - 1] != ' ')
		from--;
	int n = in_pos - from;
	for (int i = 0; n && i < SPEAKERS; i++) {
		const char *s = win[cur].speakers[i];
		int k = 0;
		while (k < n && s[k] && fold((unsigned char)s[k]) == fold((unsigned char)input[from + k]))
			k++;
		if (k == n) {
			char name[40];
			erase(from, in_pos);
			insert(name, snprintf(name, sizeof name, "%s%s", s, from ? " " : ": "));
			return;
		}
	}
}

static void scroll(int by)
{
	win[cur].scroll += by;	/* draw() knows the other end */
	if (win[cur].scroll < 0)
		win[cur].scroll = 0;
}

static void key(int c)
{
	static int state, number;
	static char utf[4];
	static int have, need;

	if (c < 0) {		/* nothing came after Esc */
		state = 0;
		return;
	}
	if (state == 1) {
		state = c == '[' || c == 'O' ? 2 : 0;
		number = 0;
		if (c >= '1' && c <= '9')
			show_window(c - '1');
		else if (c == '0')
			show_window(9);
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
		int page = rows - 4;
		switch (c) {
		case 'A': scroll(1); break;
		case 'B': scroll(-1); break;
		case 'C':
			if (in_len)
				in_pos = after(in_pos);
			else
				show_window((cur + 1) % windows);
			break;
		case 'D':
			if (in_len)
				in_pos = before(in_pos);
			else
				show_window((cur + windows - 1) % windows);
			break;
		case 'H': in_pos = 0; break;
		case 'F': in_pos = in_len; break;
		case '~':
			if (number == 5)
				scroll(page);
			else if (number == 6)
				scroll(-page);
			else if (number == 1 || number == 7)
				in_pos = 0;
			else if (number == 4 || number == 8)
				in_pos = in_len;
			else if (number == 3 && in_pos < in_len)
				erase(in_pos, after(in_pos));
		}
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
	case 27: state = 1; break;
	case '\r': case '\n': enter(); break;
	case '\t': tab(); break;
	case 8: case 127:
		if (in_pos)
			erase(before(in_pos), in_pos);
		break;
	case 'A' - 64: in_pos = 0; break;
	case 'E' - 64: in_pos = in_len; break;
	case 'K' - 64: erase(in_pos, in_len); break;
	case 'U' - 64: erase(0, in_pos); break;
	case 'W' - 64: {
		int p = in_pos;
		while (p > 0 && input[p - 1] == ' ')
			p--;
		while (p > 0 && input[p - 1] != ' ')
			p--;
		erase(p, in_pos);
		break;
	}
	case 'L' - 64: resized = 1; break;
	case 'P' - 64: recall(1); break;
	case 'N' - 64: recall(-1); break;
	case 'C' - 64:
		if (in_len)
			erase(0, in_len);
		else
			say(&win[cur], 'i', "/quit ends the program");
		break;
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

/* ---- settings ---- */

static void ask(const char *question, char *to, int size)
{
	char line[256];
	printf("%s", question);
	if (*to)
		printf(" [%s]", to);
	printf(": ");
	fflush(stdout);
	if (!fgets(line, sizeof line, stdin)) {
		printf("\n");
		exit(1);
	}
	line[strcspn(line, "\r\n")] = 0;
	if (*line)
		copy(to, line, size);
}

static int good_nick(const char *s)
{
	return *s && !strpbrk(s, " :,@!#*?") && !(*s >= '0' && *s <= '9') && *s != '-' && strlen(s) < 31;
}

static void setup(const char *path)
{
	char server[128] = "irc.libera.chat", name[NAME] = "", channels[256] = "", secret[256] = "";
	struct passwd *pw = getpwuid(getuid());
	struct termios tio = saved_tio;

	if (pw && getuid())
		copy(name, pw->pw_name, NAME);
	printf("Settings for irc, they are kept in %s\n", path);
	ask("Server", server, sizeof server);
	do
		ask("Your name there, without blanks", name, sizeof name);
	while (!good_nick(name) && (*name = 0, 1));
	tio.c_lflag &= ~ECHO;
	tcsetattr(0, TCSANOW, &tio);
	ask("Password, if the name is registered", secret, sizeof secret);
	tcsetattr(0, TCSANOW, &saved_tio);
	printf("\n");
	ask("Channels, such as #linux #esp32", channels, sizeof channels);

	unlink(path);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
	FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
	if (!f) {
		perror(path);
		exit(1);
	}
	fprintf(f, "# irc: \"plain\" in a line of its own switches the encryption off\nserver %s\nnick %s\n", server, name);
	if (*secret)
		fprintf(f, "password %s\n", secret);
	for (char *p = strtok(channels, " ,"); p; p = strtok(NULL, " ,"))
		fprintf(f, "join %s%s\n", is_channel(p) ? "" : "#", p);
	if (fclose(f)) {
		perror(path);
		exit(1);
	}
}

static int load(const char *path)
{
	char line[400];
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		char *value = line + strcspn(line, " ");
		if (*value)
			*value++ = 0;
		if (!strcmp(line, "server")) {
			char *colon = strchr(value, ':');
			if (colon) {
				*colon = 0;
				port = atoi(colon + 1);
			}
			copy(host, value, sizeof host);
		} else if (!strcmp(line, "nick"))
			copy(want_nick, value, NAME);
		else if (!strcmp(line, "password"))
			copy(password, value, sizeof password);
		else if (!strcmp(line, "plain"))
			plain = 1;
		else if (!strcmp(line, "join") && is_channel(value)) {
			char *k = value + strcspn(value, " ");
			if (*k)
				*k++ = 0;
			struct window *w = open_window(value);
			if (w != &win[0])
				copy(w->key, k, NAME);
		}
	}
	fclose(f);
	if (port < 1 || port > 65535)
		port = plain ? 6667 : 6697;
	if (!*host || strpbrk(host, "/@?# ") || !good_nick(want_nick)) {
		fprintf(stderr, "irc: server or nick in %s is wrong, see: irc setup\n", path);
		exit(1);
	}
	return 1;
}

static void on_signal(int s)
{
	if (s == SIGWINCH)
		resized = 1;
	else
		quit = 1;
}

int main(int argc, char **argv)
{
	char path[256];
	const char *home = getenv("HOME");
	struct sigaction sa = { .sa_handler = on_signal };

	if (argc > 2 || (argc == 2 && strcmp(argv[1], "setup"))) {
		fprintf(stderr, "irc         chat, /help shows the commands\nirc setup   server, name and channels\n");
		return 1;
	}
	if (tcgetattr(0, &saved_tio) || !isatty(1)) {
		fprintf(stderr, "irc: needs a terminal\n");
		return 1;
	}
	snprintf(path, sizeof path, "%s/.irc", home && *home ? home : "/root");
	win[0].text = malloc(TEXT);
	if (!win[0].text || curl_global_init(CURL_GLOBAL_DEFAULT)) {
		fprintf(stderr, "irc: not enough memory\n");
		return 1;
	}
	windows = 1;
	hist_at = -1;
	if (argc == 2 || access(path, F_OK))
		setup(path);
	if (!load(path)) {
		perror(path);
		return 1;
	}
	copy(win[0].name, host, NAME);
	sigaction(SIGWINCH, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	start_screen();
	show_window(windows > 1 ? 1 : 0);
	dial();
	while (!quit) {
		struct pollfd p[2] = { { 0, POLLIN, 0 }, { sock, POLLIN, 0 } };
		int online = sock != CURL_SOCKET_BAD;
		long left = online ? 30 : retry_at - now();

		draw();
		if (left > 0)
			poll(p, online ? 2 : 1, left > 30 ? 30000 : left * 1000);
		poll_keys(0);
		if (quit)
			break;
		if (sock == CURL_SOCKET_BAD) {
			if (now() >= retry_at)
				dial();
			continue;
		}
		receive();
		if (sock != CURL_SOCKET_BAD && now() - last_rx > 240)
			drop("No answer from the server");
		else if (sock != CURL_SOCKET_BAD && now() - last_rx > 120 && !pinged) {
			pinged = 1;
			transmit("PING :t-linux");
		}
	}
	end_screen();
	if (curl)
		curl_easy_cleanup(curl);
	return 0;
}
