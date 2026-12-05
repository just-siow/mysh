#define _XOPEN_SOURCE 700
#include "shell.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

// эти флаги меняют обработчики сигналов
static volatile sig_atomic_t pending_signal;
static volatile sig_atomic_t resized;
static void event(int sig) {
	int saved = errno;
	if(sig == SIGWINCH) {
		resized = 1;
	} else if(!pending_signal || pending_signal == SIGINT) {
		pending_signal = sig;
	}
	errno = saved;
}
typedef struct {
	int fd;
	char *text;
	size_t length, cursor, viewport;
	const char *prompt;
} Line;

static int output(int fd, const char *s, size_t n) {
	while(n) {
		ssize_t written = write(fd, s, n);
		if(written < 0 && errno == EINTR) {
			continue;
		}
		if(written <= 0) {
			return -1;
		}
		s += written;
		n -= (size_t)written;
	}
	return 0;
}
static int puts_fd(int fd, const char *s) {
	return output(fd, s, strlen(s));
}
static size_t previous(const char *s, size_t pos) {
	if(!pos) {
		return 0;
	}
	pos--;
	while(pos && ((unsigned char)s[pos] & 0xc0) == 0x80) {
		pos--;
	}
	return pos;
}
static size_t following(const char *s, size_t pos) {
	if(!s[pos]) {
		return pos;
	}
	pos++;
	while(((unsigned char)s[pos] & 0xc0) == 0x80) {
		pos++;
	}
	return pos;
}

static size_t glyph(const char *s, char visible[16], size_t *bytes, size_t *columns) {
	unsigned char c = (unsigned char)*s;
	if(c < 32 || c == 127) {
		visible[0] = c == '\n' || c == '\t' || c == '\r' ? '\\' : '^';
		if(c == '\n') {
			visible[1] = 'n';
		} else if(c == '\t') {
			visible[1] = 't';
		} else if(c == '\r') {
			visible[1] = 'r';
		} else if(c == 127) {
			visible[1] = '?';
		} else {
			visible[1] = (char)(c + 64);
		}
		*bytes = 1;
		*columns = 2;
		return 2;
	}
	mbstate_t state = {0};
	wchar_t wc;
	size_t n = mbrtowc(&wc, s, strlen(s), &state);
	if(n == (size_t)-1 || n == (size_t)-2 || n == 0 || n > 15 || wcwidth(wc) < 0) {
		visible[0] = '?';
		*bytes = 1;
		*columns = 1;
		return 1;
	}
	memcpy(visible, s, n);
	*bytes = n;
	*columns = (size_t)wcwidth(wc);
	return n;
}
static size_t width_between(const char *s, size_t start, size_t end) {
	size_t width = 0;
	while(start < end) {
		char shown[16];
		size_t bytes, columns;
		glyph(s + start, shown, &bytes, &columns);
		start += bytes;
		width += columns;
	}
	return width;
}
static int visible_text(int fd, const char *s) {
	while(*s) {
		char shown[16];
		size_t bytes, columns;
		size_t n = glyph(s, shown, &bytes, &columns);
		(void)columns;
		if(output(fd, shown, n) < 0) {
			return -1;
		}
		s += bytes;
	}
	return 0;
}
static int redraw(Line *l) {
	struct winsize size;
	size_t columns = 80;
	if(ioctl(l->fd, TIOCGWINSZ, &size) == 0 && size.ws_col) {
		columns = size.ws_col;
	}

	size_t prompt_length = strlen(l->prompt);
	if(prompt_length + 2 > columns) {
		prompt_length = columns > 2 ? columns - 2 : 0;
	}
	size_t available = columns > prompt_length + 1 ? columns - prompt_length - 1 : 1;
	if(l->viewport > l->cursor) {
		l->viewport = l->cursor;
	}
	while(l->viewport < l->cursor && width_between(l->text, l->viewport, l->cursor) >= available) {
		l->viewport = following(l->text, l->viewport);
	}
	if(puts_fd(l->fd, "\r\033[2K") < 0 || output(l->fd, l->prompt, prompt_length) < 0) {
		return -1;
	}
	size_t used = 0, i = l->viewport;
	while(i < l->length) {
		char shown[16];
		size_t bytes, width;
		size_t n = glyph(l->text + i, shown, &bytes, &width);
		if(used + width > available) {
			break;
		}
		if(output(l->fd, shown, n) < 0) {
			return -1;
		}
		used += width;
		i += bytes;
	}
	size_t position = prompt_length + width_between(l->text, l->viewport, l->cursor);
	char movement[64];
	snprintf(movement, sizeof(movement), "\r\033[%zuC", position);
	return position ? puts_fd(l->fd, movement) : puts_fd(l->fd, "\r");
}
static int replace(Line *l, size_t start, size_t end, const char *text, size_t length) {
	if(length > SIZE_MAX - l->length - 1) {
		errno = ENOMEM;
		return -1;
	}
	size_t new_length = l->length - (end - start) + length;
	char *p = malloc(new_length + 1);
	if(!p) {
		return -1;
	}
	memcpy(p, l->text, start);
	memcpy(p + start, text, length);
	memcpy(p + start + length, l->text + end, l->length - end + 1);
	free(l->text);
	l->text = p;
	l->length = new_length;
	l->cursor = start + length;
	return 0;
}
static int set_line(Line *l, const char *text) {
	l->viewport = 0;
	return replace(l, 0, l->length, text, strlen(text));
}

static int byte_read(int fd, unsigned char *c, int timeout) {
	struct pollfd p = {fd, POLLIN, 0};
	int ready = poll(&p, 1, timeout);
	if(ready < 0) {
		return errno == EINTR ? -2 : -1;
	}
	if(!ready) {
		return 0;
	}
	ssize_t n = read(fd, c, 1);
	if(n < 0) {
		return errno == EINTR ? -2 : -1;
	}
	return n ? 1 : -3;
}
enum { KEY_NONE = 256, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END, KEY_DELETE };
static int escape_key(int fd) {
	unsigned char c;
	int r = byte_read(fd, &c, 60);
	if(r <= 0) {
		return r == -1 || r == -3 ? -1 : KEY_NONE;
	}
	if(c != '[' && c != 'O') {
		return KEY_NONE;
	}
	char sequence[32];
	size_t n = 0;
	while(n + 1 < sizeof(sequence)) {
		r = byte_read(fd, &c, 60);
		if(r <= 0) {
			return r == -1 || r == -3 ? -1 : KEY_NONE;
		}
		sequence[n++] = (char)c;
		if(c >= 0x40 && c <= 0x7e) {
			break;
		}
	}
	sequence[n] = 0;
	if(!strcmp(sequence, "A")) {
		return KEY_UP;
	}
	if(!strcmp(sequence, "B")) {
		return KEY_DOWN;
	}
	if(!strcmp(sequence, "C")) {
		return KEY_RIGHT;
	}
	if(!strcmp(sequence, "D")) {
		return KEY_LEFT;
	}
	if(!strcmp(sequence, "H") || !strcmp(sequence, "1~") || !strcmp(sequence, "7~")) {
		return KEY_HOME;
	}
	if(!strcmp(sequence, "F") || !strcmp(sequence, "4~") || !strcmp(sequence, "8~")) {
		return KEY_END;
	}
	if(!strcmp(sequence, "3~")) {
		return KEY_DELETE;
	}
	return KEY_NONE;
}
static int complete(Line *l) {
	Completion result;
	if(completion_find(l->text, l->cursor, &result) < 0) {
		int saved = errno;
		if(puts_fd(l->fd, "\nmysh: completion: ") < 0 || visible_text(l->fd, strerror(saved)) < 0 ||
		   puts_fd(l->fd, "\n") < 0) {
			return -1;
		}
		return 0;
	}
	int status = 0;
	if(result.replacement) {
		status =
			replace(l, result.start, result.end, result.replacement, strlen(result.replacement));
	}
	if(!status && result.count > 1) {
		status = puts_fd(l->fd, "\nMatches:\n");

		size_t shown = result.count < 100 ? result.count : 100;
		for(size_t i = 0; !status && i < shown; i++) {
			if(puts_fd(l->fd, "  ") < 0 || visible_text(l->fd, result.matches[i]) < 0 ||
			   puts_fd(l->fd, "\n") < 0) {
				status = -1;
			}
		}
		if(!status && result.count > shown) {
			char message[100];
			snprintf(message, sizeof(message), "... %zu more; type a longer prefix\n",
					 result.count - shown);
			status = puts_fd(l->fd, message);
		}
	} else if(!status && !result.count) {
		status = puts_fd(l->fd, "\a");
	}
	completion_free(&result);
	return status;
}
static int terminal_set(int fd, const struct termios *settings) {
	int result;
	do {
		result = tcsetattr(fd, TCSANOW, settings);
	} while(result < 0 && errno == EINTR);
	return result;
}
int editor_readline(const char *prompt, const History *history, char **line, int *signal_number,
					void (*tick)(void *), void *context) {
	*line = NULL;
	*signal_number = 0;
	int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
	if(fd < 0) {
		return EDITOR_ERROR;
	}
	struct termios saved, raw;
	if(tcgetattr(fd, &saved) < 0) {
		int e = errno;
		close(fd);
		errno = e;
		return EDITOR_ERROR;
	}
	const int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGWINCH};
	struct sigaction previous_actions[sizeof(signals) / sizeof(*signals)];
	size_t installed = 0;
	int active = 0, result = EDITOR_ERROR, failure = 0;
	Line l = {.fd = fd, .prompt = prompt};
	char *draft = NULL;
	size_t selected = history ? history->count : 0;
	pending_signal = 0;
	resized = 0;
	struct sigaction action = {0};
	action.sa_handler = event;
	if(sigemptyset(&action.sa_mask) < 0) {
		goto finish;
	}
	for(; installed < sizeof(signals) / sizeof(*signals); installed++) {
		if(sigaction(signals[installed], &action, &previous_actions[installed]) < 0) {
			goto finish;
		}
	}
	raw = saved;
	raw.c_lflag &= (tcflag_t) ~(ICANON | ECHO | ECHONL | IEXTEN | ISIG);
	raw.c_iflag &= (tcflag_t) ~(IXON | ICRNL | INLCR | IGNCR);
	raw.c_cc[VMIN] = 1;
	raw.c_cc[VTIME] = 0;
	if(terminal_set(fd, &raw) < 0) {
		goto finish;
	}
	active = 1;
	l.text = malloc(1);
	if(!l.text) {
		goto finish;
	}
	l.text[0] = 0;
	if(redraw(&l) < 0) {
		goto finish;
	}
	for(;;) {
		if(tick) {
			tick(context);
		}
		if(pending_signal) {
			*signal_number = pending_signal;
			result = pending_signal == SIGINT ? EDITOR_CANCEL : EDITOR_SIGNAL;
			if(puts_fd(fd, "\n") < 0) {
				result = EDITOR_ERROR;
			}
			break;
		}
		if(resized) {
			resized = 0;
			if(redraw(&l) < 0) {
				break;
			}
		}
		unsigned char c;

		// иногда возвращаемся в цикл даже без клавиши, чтобы проверить сигналы
		int r = byte_read(fd, &c, 100);
		if(r == -2 || r == 0) {
			continue;
		}
		if(r == -3) {
			result = EDITOR_EOF;
			break;
		}
		if(r < 0) {
			break;
		}
		int key = c == 27 ? escape_key(fd) : c;
		if(key < 0) {
			break;
		}
		if(key == '\r' || key == '\n') {
			if(replace(&l, l.length, l.length, "\n", 1) < 0) {
				break;
			}
			if(puts_fd(fd, "\n") < 0) {
				break;
			}
			*line = l.text;
			l.text = NULL;
			result = EDITOR_LINE;
			break;
		}
		if(key == 3 || key == 26) {
			if(puts_fd(fd, key == 3 ? "^C\n" : "^Z\n") < 0) {
				break;
			}
			result = EDITOR_CANCEL;
			break;
		}
		if(key == 4 && !l.length) {
			if(puts_fd(fd, "\n") < 0) {
				break;
			}
			result = EDITOR_EOF;
			break;
		}
		if(key == KEY_UP || key == KEY_DOWN) {
			if(history && history->count) {
				if(key == KEY_UP && selected) {
					if(selected == history->count) {
						free(draft);
						draft = strdup(l.text);
						if(!draft) {
							break;
						}
					}
					selected--;
					if(set_line(&l, history_get(history, selected)) < 0) {
						break;
					}
				} else if(key == KEY_DOWN && selected < history->count) {
					selected++;
					if(set_line(&l, selected == history->count
										? draft
										: history_get(history, selected)) < 0) {
						break;
					}
				}
			}
		} else if(key == KEY_LEFT) {
			l.cursor = previous(l.text, l.cursor);
		} else if(key == KEY_RIGHT) {
			l.cursor = following(l.text, l.cursor);
		} else if(key == KEY_HOME || key == 1) {
			l.cursor = 0;
			l.viewport = 0;
		} else if(key == KEY_END || key == 5) {
			l.cursor = l.length;
		} else if(key == 127 || key == 8) {
			if(l.cursor && replace(&l, previous(l.text, l.cursor), l.cursor, "", 0) < 0) {
				break;
			}
		} else if(key == KEY_DELETE || key == 4) {
			if(l.cursor < l.length &&
			   replace(&l, l.cursor, following(l.text, l.cursor), "", 0) < 0) {
				break;
			}
		} else if(key == 21) {
			if(replace(&l, 0, l.cursor, "", 0) < 0) {
				break;
			}
		} else if(key == 11) {
			if(replace(&l, l.cursor, l.length, "", 0) < 0) {
				break;
			}
		} else if(key == '\t') {
			if(complete(&l) < 0) {
				break;
			}
		} else if(key >= 32 && key < 256) {
			char byte = (char)key;
			if(replace(&l, l.cursor, l.cursor, &byte, 1) < 0) {
				break;
			}
		} else if(key != KEY_NONE && puts_fd(fd, "\a") < 0) {
			break;
		}
		if(redraw(&l) < 0) {
			break;
		}
	}
finish:
	failure = errno;
	if(active && terminal_set(fd, &saved) < 0) {
		failure = errno;
		result = EDITOR_ERROR;
	}
	while(installed) {
		installed--;
		if(sigaction(signals[installed], &previous_actions[installed], NULL) < 0) {
			failure = errno;
			result = EDITOR_ERROR;
		}
	}
	if(close(fd) < 0) {
		failure = errno;
		result = EDITOR_ERROR;
	}
	free(l.text);
	free(draft);
	if(result == EDITOR_ERROR) {
		free(*line);
		*line = NULL;
	}
	errno = failure;
	return result;
}

int history_add(History *h, const char *text) {
	size_t length = strlen(text);
	if(length && text[length - 1] == '\n') {
		length--;
	}
	size_t i = 0;
	while(i < length && isspace((unsigned char)text[i])) {
		i++;
	}
	if(i == length) {
		return 0;
	}
	if(h->count && strlen(h->items[h->count - 1]) == length &&
	   !memcmp(h->items[h->count - 1], text, length)) {
		return 0;
	}
	char *item = malloc(length + 1);
	if(!item) {
		return -1;
	}
	memcpy(item, text, length);
	item[length] = 0;
	if(h->count < HISTORY_LIMIT) {
		char **items = realloc(h->items, (h->count + 1) * sizeof(*items));
		if(!items) {
			free(item);
			return -1;
		}
		h->items = items;
	} else {
		free(h->items[0]);
		memmove(h->items, h->items + 1, (h->count - 1) * sizeof(*h->items));
		h->count--;
	}
	h->items[h->count++] = item;
	return 0;
}
const char *history_get(const History *h, size_t index) {
	return h && index < h->count ? h->items[index] : NULL;
}
void history_free(History *h) {
	for(size_t i = 0; i < h->count; i++) {
		free(h->items[i]);
	}
	free(h->items);
	*h = (History){0};
}

static int separator(char c) {
	return c && strchr(" \t\n|&;()<>", c) != NULL;
}

static size_t word_start(const char *s, size_t cursor, int *comment) {
	size_t start = 0;
	char quote = 0;
	*comment = 0;
	for(size_t i = 0; i < cursor; i++) {
		char c = s[i];
		if(*comment) {
			if(c == '\n') {
				*comment = 0;
				start = i + 1;
			}
			continue;
		}
		if(quote) {
			if(c == quote) {
				quote = 0;
			} else if(quote == '"' && c == '\\' && i + 1 < cursor && strchr("\"\\\n", s[i + 1])) {
				i++;
			}
		} else if(c == '\\' && i + 1 < cursor) {
			i++;
		} else if(c == '\'' || c == '"') {
			quote = c;
		} else if(c == '#' && i == start) {
			*comment = 1;
		} else if(separator(c)) {
			start = i + 1;
		}
	}
	return start;
}
static size_t word_end(const char *s, size_t start) {
	char quote = 0;
	size_t i = start;
	for(; s[i]; i++) {
		char c = s[i];
		if(quote) {
			if(c == quote) {
				quote = 0;
			} else if(quote == '"' && c == '\\' && s[i + 1] && strchr("\"\\\n", s[i + 1])) {
				i++;
			}
		} else if(c == '\\' && s[i + 1]) {
			i++;
		} else if(c == '\'' || c == '"') {
			quote = c;
		} else if(separator(c)) {
			break;
		}
	}
	return i;
}
static char *decode(const char *s, size_t start, size_t end) {
	char *word = malloc(end - start + 1);
	if(!word) {
		return NULL;
	}
	size_t n = 0;
	char quote = 0;
	for(size_t i = start; i < end; i++) {
		char c = s[i];
		if(quote) {
			if(c == quote) {
				quote = 0;
				continue;
			}
			if(quote == '"' && c == '\\' && i + 1 < end && strchr("\"\\\n", s[i + 1])) {
				c = s[++i];
				if(c == '\n') {
					continue;
				}
			}
		} else if(c == '\'' || c == '"') {
			quote = c;
			continue;
		} else if(c == '\\' && i + 1 < end) {
			c = s[++i];
			if(c == '\n') {
				continue;
			}
		}
		word[n++] = c;
	}
	word[n] = 0;
	return word;
}
static char *encode(const char *word, size_t length, int space) {
	int quote = !*word;
	for(const unsigned char *p = (const unsigned char *)word; *p; p++) {
		if(*p < 32 || *p == 127 || strchr(" \t\n|&;()<>'\"\\$`*?[]{}~#=", *p)) {
			quote = 1;
		}
	}
	size_t n = 0;
	char *out = malloc(length * 4 + 4);
	if(!out) {
		return NULL;
	}
	if(quote) {
		out[n++] = '\'';
	}
	for(size_t i = 0; i < length; i++) {
		if(quote && word[i] == '\'') {
			memcpy(out + n, "'\\''", 4);
			n += 4;
		} else {
			out[n++] = word[i];
		}
	}
	if(quote) {
		out[n++] = '\'';
	}
	if(space) {
		out[n++] = ' ';
	}
	out[n] = 0;
	return out;
}
static int compare(const void *a, const void *b) {
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}
void completion_free(Completion *r) {
	for(size_t i = 0; i < r->count; i++) {
		free(r->matches[i]);
	}
	free(r->matches);
	free(r->replacement);
	*r = (Completion){0};
}
int completion_find(const char *line, size_t cursor, Completion *r) {
	*r = (Completion){0};
	if(cursor > strlen(line)) {
		errno = EINVAL;
		return -1;
	}
	int comment;
	r->start = word_start(line, cursor, &comment);
	if(comment) {
		return 0;
	}
	r->end = word_end(line, r->start);
	char *prefix = decode(line, r->start, cursor);
	if(!prefix) {
		return -1;
	}
	char *slash = strrchr(prefix, '/');
	size_t path_length = slash ? (size_t)(slash - prefix + 1) : 0;
	const char *base = prefix + path_length;
	char *directory = malloc(path_length + 2);
	if(!directory) {
		free(prefix);
		return -1;
	}
	if(path_length) {
		memcpy(directory, prefix, path_length);
		directory[path_length] = 0;
	} else {
		strcpy(directory, ".");
	}
	DIR *dir = opendir(directory);
	free(directory);
	if(!dir) {
		int e = errno;
		free(prefix);
		errno = e;
		return -1;
	}
	int saved_error = 0;
	for(;;) {
		errno = 0;
		struct dirent *entry = readdir(dir);
		if(!entry) {
			saved_error = errno;
			break;
		}
		const char *name = entry->d_name;
		if(!strcmp(name, ".") || !strcmp(name, "..")) {
			continue;
		}
		if(name[0] == '.' && base[0] != '.') {
			continue;
		}
		if(strncmp(name, base, strlen(base))) {
			continue;
		}
		struct stat info;
		int isdir = 0;
		if(fstatat(dirfd(dir), name, &info, 0) == 0) {
			isdir = S_ISDIR(info.st_mode);
		}

		char *match = malloc(strlen(name) + 2);
		if(!match) {
			saved_error = ENOMEM;
			break;
		}
		strcpy(match, name);
		if(isdir) {
			strcat(match, "/");
		}
		char **matches = realloc(r->matches, (r->count + 1) * sizeof(*matches));
		if(!matches) {
			free(match);
			saved_error = ENOMEM;
			break;
		}
		r->matches = matches;
		r->matches[r->count++] = match;
	}
	if(closedir(dir) < 0 && !saved_error) {
		saved_error = errno;
	}
	if(!saved_error && r->count) {
		qsort(r->matches, r->count, sizeof(*r->matches), compare);
		size_t common = strlen(r->matches[0]);
		for(size_t i = 1; i < r->count; i++) {
			size_t j = 0;
			while(j < common && r->matches[0][j] == r->matches[i][j]) {
				j++;
			}
			common = j;
		}

		// не обрезаем многобайтовую букву посередине
		while(common && ((unsigned char)r->matches[0][common] & 0xc0) == 0x80) {
			common--;
		}
		if(r->count == 1 || common > strlen(base)) {
			char *word = malloc(path_length + common + 1);
			if(!word) {
				saved_error = ENOMEM;
			} else {
				memcpy(word, prefix, path_length);
				memcpy(word + path_length, r->matches[0], common);
				word[path_length + common] = 0;
				int space = r->count == 1 && path_length + common > 0 &&
							word[path_length + common - 1] != '/' && line[r->end] != ' ' &&
							line[r->end] != '\t';
				r->replacement = encode(word, path_length + common, space);
				free(word);
				if(!r->replacement) {
					saved_error = ENOMEM;
				}
			}
		}
	}
	free(prefix);
	if(saved_error) {
		completion_free(r);
		errno = saved_error;
		return -1;
	}
	return 0;
}
