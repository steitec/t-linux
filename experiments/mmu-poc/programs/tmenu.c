// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The menu of the T-Deck: settings and programs by touch or trackball.
 *
 * Waits for KEY_MENU, the trackball held down, and then shows the menu on a
 * console of its own over whatever is running. The settings are made with the
 * commands "display", "beep" and "wifi". A program runs on a third console, as the
 * user who is logged in on the display; nobody logged in, no menu.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/input.h>
#include <linux/vt.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define LOGIN_VT	1
#define MENU_VT		2
#define PROGRAM_VT	3

#define COLS		53
#define FONT_W		6
#define FONT_H		10
#define STATUS_LINE	10		/* pixels above the console */
#define TOP		2		/* first text line of the tiles */
#define TILE_H		5		/* with an empty line below */
#define TILE_W		26
#define MAX_TILES	8
#define MAX_PROGRAMS	(MAX_TILES - 1)

#define IDLE_MS		30000
#define FAILED_MS	3000		/* ended this fast: show why */

#define SETTINGS	"/etc/display.conf"
#define PROGRAMS	"/etc/menu.conf"
#define PROGRAMS_DEFAULT "/usr/share/t-linux/menu.conf"
#define BRIGHTNESS	"/sys/class/backlight/fb_st7789v/brightness"
#define KEY_LIGHT	"/sys/class/leds/tdeck::kbd_backlight/brightness"
#define BEEP		"/sys/devices/platform/60016000.beeper/volume"
#define RADIO		"/sys/class/net/espsta0/radio"

enum page { MAIN, PROGRAM_LIST, CONFIRM, GOODBYE };
enum { T_WIFI, T_TIMEOUT, T_BRIGHTNESS, T_KEYS, T_BEEP, T_PROGRAMS, T_POWER, T_CLOSE };
enum { S_TIMEOUT, S_BRIGHTNESS, S_KEYS, S_BEEP, SETTING_COUNT };

struct program {
	char name[21];
	char command[100];
};

struct tile {
	char name[24];
	char value[16];
};

static struct program programs[MAX_PROGRAMS];
static int program_count;
static struct tile tiles[MAX_TILES];
static int tile_count, selected;
static enum page page;

static int settings[SETTING_COUNT];
static int changed[SETTING_COUNT];	/* the command has to be run */
static int radio_on;

static pid_t wifi_pid, setting_pid, program_pid;
static char program_name[21];
static long long program_start;

static int tty = -1, touch = -1;	/* tty >= 0: the menu is open */
static int back = LOGIN_VT;		/* console to return to */
static int touch_x, touch_y, touch_tile = -1;
static int child_pipe[2];

/* Layout: two columns, an odd last tile takes both. */

static int tile_wide(int i, int count)
{
	return i == count - 1 && count % 2;
}

static int tile_at(int x, int y, int count)
{
	int row = (y - STATUS_LINE) / FONT_H - TOP, col = x / FONT_W, i;

	if (y < STATUS_LINE || row < 0)
		return -1;
	i = row / TILE_H * 2;
	if (col > TILE_W && !tile_wide(i, count))
		i++;
	return i < count ? i : -1;
}

static int tile_next(int i, char direction, int count)
{
	switch (direction) {
	case 'A':
		return i >= 2 ? i - 2 : i;
	case 'B':
		if (i + 2 < count)
			return i + 2;
		return i / 2 < (count - 1) / 2 ? count - 1 : i;
	case 'C':
		return i + 1 < count ? i + 1 : i;
	case 'D':
		return i > 0 ? i - 1 : i;
	}
	return i;
}

/* The next one of the list, behind the last the first. "never" is 0. */
static int next_value(int setting, int now)
{
	static const int list[SETTING_COUNT][5] = {
		[S_TIMEOUT] = { 1, 3, 5, 10, 0 },
		[S_BRIGHTNESS] = { 4, 8, 12, 16 },
		[S_KEYS] = { 0, 40, 255 },
		[S_BEEP] = { 0, 4, 8 },
	};
	static const int length[SETTING_COUNT] = { 5, 4, 3, 3 };
	int i;

	if (setting == S_TIMEOUT && !now)
		return list[setting][0];
	for (i = 0; i < length[setting]; i++)
		if (list[setting][i] > now)
			return list[setting][i];
	return setting == S_TIMEOUT ? 0 : list[setting][0];
}

static char *trim(char *s)
{
	char *end;

	while (isspace((unsigned char)*s))
		s++;
	end = s + strlen(s);
	while (end > s && isspace((unsigned char)end[-1]))
		end--;
	*end = 0;
	return s;
}

static int parse_program(char *line, struct program *p)
{
	char *command = strchr(line, '=');

	if (!command)
		return 0;
	*command++ = 0;
	line = trim(line);
	command = trim(command);
	if (!*line || *line == '#' || !*command ||
	    strlen(command) >= sizeof(p->command))
		return 0;
	snprintf(p->name, sizeof(p->name), "%s", line);
	strcpy(p->command, command);
	return 1;
}

/*
 * A line of /proc/PID/stat: is it the session on the login console? While
 * nobody is logged in that is getty or login.
 */
static int is_login_session(const char *stat)
{
	const char *name = strchr(stat, '('), *rest = strrchr(stat, ')');
	int pid, session, device;

	if (!name || !rest || sscanf(stat, "%d", &pid) != 1 ||
	    sscanf(rest + 1, " %*c %*d %*d %d %d", &session, &device) != 2)
		return 0;
	return pid == session && device == (4 << 8 | LOGIN_VT) &&
	       strncmp(name, "(getty)", 7) && strncmp(name, "(login)", 7);
}

static int read_file(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = 0;
	return n;
}

static int read_number(const char *path, int otherwise)
{
	char buf[16];

	return read_file(path, buf, sizeof(buf)) > 0 ? atoi(buf) : otherwise;
}

static int logged_in(uid_t *uid)
{
	DIR *proc = opendir("/proc");
	struct dirent *d;
	int found = 0;

	if (!proc)
		return 0;
	while (!found && (d = readdir(proc))) {
		char path[32], line[160];
		struct stat st;

		if (!isdigit((unsigned char)d->d_name[0]))
			continue;
		snprintf(path, sizeof(path), "/proc/%.10s/stat", d->d_name);
		if (read_file(path, line, sizeof(line)) > 0 &&
		    is_login_session(line) && !stat(path, &st)) {
			*uid = st.st_uid;
			found = 1;
		}
	}
	closedir(proc);
	return found;
}

static void read_programs(void)
{
	FILE *f = fopen(PROGRAMS, "re");
	char line[160];

	if (!f)
		f = fopen(PROGRAMS_DEFAULT, "re");
	program_count = 0;
	if (!f)
		return;
	while (program_count < MAX_PROGRAMS && fgets(line, sizeof(line), f))
		program_count += parse_program(line, &programs[program_count]);
	fclose(f);
}

static void read_settings(void)
{
	char buf[160], *p;

	if (!changed[S_TIMEOUT]) {
		settings[S_TIMEOUT] = 3;
		if (read_file(SETTINGS, buf, sizeof(buf)) > 0 &&
		    (p = strstr(buf, "TIMEOUT=")))
			settings[S_TIMEOUT] = atoi(p + 8);
	}
	if (!changed[S_BRIGHTNESS])
		settings[S_BRIGHTNESS] = read_number(BRIGHTNESS, 16);
	if (!changed[S_KEYS])
		settings[S_KEYS] = read_number(KEY_LIGHT, 0);
	if (!changed[S_BEEP])
		settings[S_BEEP] = read_number(BEEP, 0);
	radio_on = read_number(RADIO, 0);
}

static void add_tile(const char *name, const char *value)
{
	struct tile *t = &tiles[tile_count++];

	snprintf(t->name, sizeof(t->name), "%.23s", name);
	snprintf(t->value, sizeof(t->value), "%.15s", value);
}

static void make_tiles(void)
{
	char value[16];
	int i, n;

	tile_count = 0;
	switch (page) {
	case MAIN:
		add_tile("WiFi", wifi_pid ? "..." : radio_on ? "on" : "off");
		n = settings[S_TIMEOUT];
		snprintf(value, sizeof(value), n ? "%d min" : "never", n);
		add_tile("Screen off", value);
		snprintf(value, sizeof(value), "%d of 16",
			 settings[S_BRIGHTNESS]);
		add_tile("Brightness", value);
		n = settings[S_KEYS];
		snprintf(value, sizeof(value), "%d", n);
		add_tile("Key light", !n ? "off" : n == 40 ? "low" :
				      n == 255 ? "high" : value);
		n = settings[S_BEEP];
		add_tile("Beep", !n ? "off" : n <= 4 ? "low" : "high");
		add_tile("Programs", program_pid ? program_name : "");
		add_tile("Power off", "");
		add_tile("Close", "");
		break;
	case PROGRAM_LIST:
		if (program_pid)	/* one at a time */
			add_tile(program_name, "running");
		else
			for (i = 0; i < program_count; i++)
				add_tile(programs[i].name, "");
		add_tile("Back", "");
		break;
	case CONFIRM:
		add_tile("Cancel", "");
		add_tile("Power off", "now");
		break;
	case GOODBYE:
		break;
	}
	if (selected >= tile_count)
		selected = 0;
}

static int format_tile(char *out, size_t size, int i)
{
	int wide = tile_wide(i, tile_count) ? COLS : TILE_W;
	int row = TOP + i / 2 * TILE_H + 1, col = i % 2 * (TILE_W + 1) + 1;
	int line, n = 0;

	n += snprintf(out + n, size - n, "\033[%sm",
		      i == selected ? "0;30;47" : "0;1;37;44");
	for (line = 0; line < TILE_H - 1; line++)
		n += snprintf(out + n, size - n, "\033[%d;%dH  %-*s",
			      row + line, col, wide - 2,
			      line == 1 ? tiles[i].name :
			      line == 2 ? tiles[i].value : "");
	return n;
}

static void draw(int clear)
{
	static const char *const title[] = {
		[MAIN] = "Menu", [PROGRAM_LIST] = "Programs",
		[CONFIRM] = "Power off?", [GOODBYE] = "Shutting down ...",
	};
	char out[320];
	int i, n;

	if (tty < 0)
		return;
	make_tiles();
	if (clear) {
		n = snprintf(out, sizeof(out), "\033[0m\033[?25l\033[H\033[J"
			     "\033[1m  %s\033[0m", title[page]);
		if (page != GOODBYE)
			n += snprintf(out + n, sizeof(out) - n,
				      "\033[23;3HTap, or roll and click");
		if (write(tty, out, n) < 0)
			return;
	}
	for (i = 0; i < tile_count; i++) {
		n = format_tile(out, sizeof(out), i);
		if (write(tty, out, n) < 0)
			return;
	}
}

static void show_page(enum page next)
{
	page = next;
	selected = 0;
	draw(1);
}

static long long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void child_ended(int sig)
{
	int saved = errno;
	ssize_t n = write(child_pipe[1], "", 1);

	(void)sig;
	(void)n;
	errno = saved;
}

/*
 * The child borrows our memory until it runs the new program, so everything
 * is prepared before. user is NULL for root without a console.
 */
static __attribute__((noinline)) pid_t
start(char *const argv[], char *const env[], int fd, const struct passwd *user,
      const gid_t *groups, int group_count)
{
	pid_t pid = vfork();

	if (pid)
		return pid;
	setsid();
	if (user) {
		if (ioctl(fd, TIOCSCTTY, 0) ||
		    setgroups(group_count, groups) ||
		    setgid(user->pw_gid) || setuid(user->pw_uid))
			_exit(126);
		if (chdir(user->pw_dir) && chdir("/"))
			_exit(126);
	}
	dup2(fd, 0);
	dup2(fd, 1);
	dup2(fd, 2);
	execve(argv[0], argv, env);
	_exit(127);
}

#define PATH "PATH=/bin:/sbin:/usr/bin:/usr/sbin"

static pid_t start_command(const char *path, const char *a, const char *b)
{
	char *argv[] = { (char *)path, (char *)a, (char *)b, NULL };
	char *env[] = { PATH, "HOME=/", NULL };
	int fd = open("/dev/null", O_RDWR | O_CLOEXEC);
	pid_t pid;

	if (fd < 0)
		return 0;
	pid = start(argv, env, fd, NULL, NULL, 0);
	close(fd);
	return pid > 0 ? pid : 0;
}

/* One at a time, the latest value of each. */
static void send_settings(void)
{
	char value[8];
	int i;

	for (i = 0; i < SETTING_COUNT && !setting_pid; i++) {
		if (!changed[i])
			continue;
		changed[i] = 0;
		snprintf(value, sizeof(value), "%d", settings[i]);
		if (i == S_BRIGHTNESS)
			setting_pid = start_command("/usr/bin/display", value,
						    NULL);
		else if (i == S_BEEP)	/* plays it too */
			setting_pid = start_command("/usr/bin/beep", "volume",
						    value);
		else
			setting_pid = start_command("/usr/bin/display",
						    i == S_KEYS ? "keys" :
						    "timeout", value);
	}
}

static void switch_to(int fd, int vt)
{
	if (!ioctl(fd, VT_ACTIVATE, vt))
		ioctl(fd, VT_WAITACTIVE, vt);
}

static int open_console(int vt)
{
	char path[12];

	snprintf(path, sizeof(path), "/dev/tty%d", vt);
	return open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
}

static int open_input(const char *name)
{
	char path[24], found[48];
	int i, fd;

	for (i = 0; i < 8; i++) {
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		memset(found, 0, sizeof(found));
		ioctl(fd, EVIOCGNAME(sizeof(found) - 1), found);
		if (strstr(found, name))
			return fd;
		close(fd);
	}
	return -1;
}

static void close_menu(void)
{
	int console = tty;

	if (console < 0)
		return;
	tty = -1;
	if (touch >= 0)
		close(touch);
	touch = -1;
	switch_to(console, back);
	close(console);
	console = open_console(LOGIN_VT);
	if (console < 0)
		return;
	/* gives the memory back; fails while one is in use */
	ioctl(console, VT_DISALLOCATE, MENU_VT);
	if (back != PROGRAM_VT && !program_pid)
		ioctl(console, VT_DISALLOCATE, PROGRAM_VT);
	close(console);
}

static void open_menu(void)
{
	struct input_absinfo abs;
	struct vt_stat vt;
	struct termios t;
	uid_t uid;

	if (tty >= 0 || !logged_in(&uid))
		return;
	tty = open_console(MENU_VT);
	if (tty < 0)
		return;
	back = LOGIN_VT;
	if (!ioctl(tty, VT_GETSTATE, &vt) && vt.v_active != MENU_VT &&
	    (vt.v_active != PROGRAM_VT || program_pid))
		back = vt.v_active;
	if (!tcgetattr(tty, &t)) {
		t.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
		t.c_iflag &= ~(ICRNL | IXON);
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
		tcsetattr(tty, TCSAFLUSH, &t);
	}
	/* a coordinate that did not change since the last touch is not sent */
	touch = open_input("Goodix");
	touch_x = touch_y = 0;
	touch_tile = -1;
	if (touch >= 0 && !ioctl(touch, EVIOCGABS(ABS_X), &abs))
		touch_x = abs.value;
	if (touch >= 0 && !ioctl(touch, EVIOCGABS(ABS_Y), &abs))
		touch_y = abs.value;

	read_settings();
	show_page(MAIN);
	switch_to(tty, MENU_VT);
}

static void start_program(const struct program *p)
{
	char home[80], name[48], logname[48], shell[64];
	char *env[] = { PATH, "TERM=linux", "EDITOR=nano", home, name, logname,
			shell, NULL };
	char command[sizeof(p->command) + 8];
	char *argv[] = { "/bin/sh", "-c", command, NULL };
	struct passwd *user;
	struct termios t;
	gid_t groups[16];
	int fd, count = 16;
	uid_t uid;

	if (!logged_in(&uid) || !(user = getpwuid(uid)))
		return;
	if (getgrouplist(user->pw_name, user->pw_gid, groups, &count) < 0)
		count = 16;
	snprintf(home, sizeof(home), "HOME=%s", user->pw_dir);
	snprintf(name, sizeof(name), "USER=%s", user->pw_name);
	snprintf(logname, sizeof(logname), "LOGNAME=%s", user->pw_name);
	snprintf(shell, sizeof(shell), "SHELL=%s", user->pw_shell);
	snprintf(command, sizeof(command), "exec %s", p->command);

	fd = open_console(PROGRAM_VT);
	if (fd < 0)
		return;
	if (fchown(fd, uid, (gid_t)-1))
		perror("tty");
	if (!tcgetattr(fd, &t)) {	/* the last program may have left it raw */
		t.c_iflag = ICRNL | IXON | (t.c_iflag & IUTF8);
		t.c_oflag = OPOST | ONLCR;
		t.c_lflag = ISIG | ICANON | IEXTEN | ECHO | ECHOE | ECHOK |
			    ECHOCTL | ECHOKE;
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
		tcsetattr(fd, TCSAFLUSH, &t);
	}
	if (write(fd, "\033[0m\033[?25h\033[H\033[J", 17) < 0)
		perror("tty");
	program_start = now_ms();
	program_pid = start(argv, env, fd, user, groups, count);
	close(fd);
	if (program_pid < 0) {
		program_pid = 0;
		return;
	}
	strcpy(program_name, p->name);
	back = PROGRAM_VT;
	close_menu();
}

static void program_ended(int status)
{
	int failed = WIFEXITED(status) && WEXITSTATUS(status) &&
		     now_ms() - program_start < FAILED_MS;
	char out[96];
	int fd, n;

	program_pid = 0;
	if (tty >= 0) {			/* the menu is open over it */
		back = LOGIN_VT;
		draw(page == PROGRAM_LIST);
		return;
	}
	if (failed && (fd = open_console(PROGRAM_VT)) >= 0) {
		n = snprintf(out, sizeof(out), "\r\n%s ended with error %d.\r\n"
			     "Hold the trackball for the menu.\r\n",
			     program_name, WEXITSTATUS(status));
		n = write(fd, out, n);
		close(fd);
		if (n > 0)
			return;
	}
	open_menu();
	if (tty < 0 && (fd = open_console(LOGIN_VT)) >= 0) {
		switch_to(fd, LOGIN_VT);
		close(fd);
	}
}

static void reap(void)
{
	char drop[16];
	int status;
	pid_t pid;

	while (read(child_pipe[0], drop, sizeof(drop)) > 0)
		;
	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		if (pid == program_pid) {
			program_ended(status);
		} else if (pid == wifi_pid) {
			wifi_pid = 0;
			radio_on = read_number(RADIO, 0);
			draw(0);
		} else if (pid == setting_pid) {
			setting_pid = 0;
		}
	}
	send_settings();
}

static void change(int setting)
{
	settings[setting] = next_value(setting, settings[setting]);
	changed[setting] = 1;
	send_settings();
	draw(0);
}

static void go_back(void)
{
	if (page == MAIN)
		close_menu();
	else if (page != GOODBYE)
		show_page(MAIN);
}

static void activate(int i)
{
	if (i < 0 || i >= tile_count)
		return;
	if (page == CONFIRM) {
		if (i == 0) {
			show_page(MAIN);
		} else {
			show_page(GOODBYE);
			start_command("/sbin/poweroff", NULL, NULL);
		}
		return;
	}
	if (page == PROGRAM_LIST) {
		if (i == tile_count - 1)
			show_page(MAIN);
		else if (program_pid)
			back = PROGRAM_VT, close_menu();
		else
			start_program(&programs[i]);
		return;
	}
	switch (i) {
	case T_WIFI:
		if (!wifi_pid)
			wifi_pid = start_command("/usr/bin/wifi",
						 radio_on ? "off" : "on", NULL);
		draw(0);
		break;
	case T_TIMEOUT:
		change(S_TIMEOUT);
		break;
	case T_BRIGHTNESS:
		change(S_BRIGHTNESS);
		break;
	case T_KEYS:
		change(S_KEYS);
		break;
	case T_BEEP:
		change(S_BEEP);
		break;
	case T_PROGRAMS:
		read_programs();
		show_page(PROGRAM_LIST);
		break;
	case T_POWER:
		show_page(CONFIRM);
		break;
	case T_CLOSE:
		close_menu();
		break;
	}
}

/* Trackball and keyboard come as from any keyboard. */
static void read_keys(void)
{
	char buf[32];
	ssize_t n = read(tty, buf, sizeof(buf)), i;

	for (i = 0; i < n && tty >= 0; i++) {
		if (buf[i] == '\r' || buf[i] == '\n' || buf[i] == ' ') {
			activate(selected);
		} else if (buf[i] == 'q') {
			go_back();
		} else if (buf[i] == '\033') {
			if (i + 2 < n && buf[i + 1] == '[') {
				i += 2;
				selected = tile_next(selected, buf[i],
						     tile_count);
				draw(0);
			} else {
				go_back();
			}
		}
	}
	if (n <= 0)
		close_menu();
}

/* Counts when the finger leaves the tile it came down on. */
static void touched(int down)
{
	int i = tile_at(touch_x, touch_y, tile_count);

	if (down) {
		touch_tile = i;
		if (i >= 0) {
			selected = i;
			draw(0);
		}
	} else {
		if (i >= 0 && i == touch_tile)
			activate(i);
		touch_tile = -1;
	}
}

static void read_touch(void)
{
	struct input_event e;
	int button = -1;

	while (touch >= 0 && read(touch, &e, sizeof(e)) == sizeof(e)) {
		if (e.type == EV_ABS && e.code == ABS_X)
			touch_x = e.value;
		else if (e.type == EV_ABS && e.code == ABS_Y)
			touch_y = e.value;
		else if (e.type == EV_KEY && e.code == BTN_TOUCH)
			button = e.value;
		else if (e.type == EV_SYN && button >= 0) {
			touched(button);
			button = -1;
		}
	}
}

static void read_menu_key(int ball)
{
	struct input_event e;

	while (read(ball, &e, sizeof(e)) == sizeof(e)) {
		if (e.type != EV_KEY || e.code != KEY_MENU || e.value != 1)
			continue;
		if (tty < 0)
			open_menu();
		else if (page != GOODBYE)
			close_menu();
	}
}

static int menu_key_only(int ball)
{
	unsigned char codes[KEY_MENU / 8 + 1] = { 0 };
	struct input_mask mask = {
		.type = EV_KEY,
		.codes_size = sizeof(codes),
		.codes_ptr = (unsigned long)codes,
	};

	codes[KEY_MENU / 8] = 1 << KEY_MENU % 8;
	return ioctl(ball, EVIOCSMASK, &mask);
}

int main(void)
{
	struct sigaction sa = { .sa_handler = child_ended,
				.sa_flags = SA_RESTART | SA_NOCLDSTOP };
	int ball = open_input("T-Deck trackball");
	long long until = 0;

	if (ball < 0 || pipe2(child_pipe, O_NONBLOCK | O_CLOEXEC)) {
		fputs("tmenu: no trackball\n", stderr);
		return 1;
	}
	/* otherwise every step of the trackball would wake us */
	if (menu_key_only(ball))
		perror("tmenu: trackball");
	sigaction(SIGCHLD, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	for (;;) {
		struct pollfd p[] = {
			{ .fd = ball, .events = POLLIN },
			{ .fd = child_pipe[0], .events = POLLIN },
			{ .fd = tty, .events = POLLIN },
			{ .fd = touch, .events = POLLIN },
		};
		int was_open = tty >= 0, wait = -1;

		if (was_open && page != GOODBYE) {
			long long left = until - now_ms();

			wait = left > 0 ? left : 0;
		}
		if (poll(p, 4, wait) < 0) {
			if (errno == EINTR)
				continue;
			return 1;
		}
		if (p[0].revents & (POLLERR | POLLHUP))
			return 1;
		if (p[1].revents)
			reap();
		if (p[0].revents)
			read_menu_key(ball);
		/* not if one of them has just been closed or opened */
		if (p[2].revents && tty >= 0 && tty == p[2].fd)
			read_keys();
		if (p[3].revents && touch >= 0 && touch == p[3].fd)
			read_touch();
		if (was_open && tty >= 0 && page != GOODBYE &&
		    !(p[0].revents | p[2].revents | p[3].revents) &&
		    now_ms() >= until)
			close_menu();
		if (!was_open || p[0].revents || p[2].revents || p[3].revents)
			until = now_ms() + IDLE_MS;
	}
}
