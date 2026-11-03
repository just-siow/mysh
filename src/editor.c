/* Свой редактор на termios/read/write: без readline/libedit и внешних библиотек. */
#define _XOPEN_SOURCE 700
#include "editor.h"
#include "completion.h"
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

/* Только данные обработчиков сигналов имеют глобальное изменяемое состояние. */
static volatile sig_atomic_t pending_signal;
static volatile sig_atomic_t resized;
static void event(int sig) {
    int saved = errno;
    if (sig == SIGWINCH)
        resized = 1;
    else if (!pending_signal || pending_signal == SIGINT)
        pending_signal = sig;
    errno = saved;
}
typedef struct {
    int fd;
    char *text;
    size_t length, cursor, viewport;
    const char *prompt;
} Line;

static int output(int fd, const char *s, size_t n) {
    while (n) {
        ssize_t written = write(fd, s, n);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
            return -1;
        s += written;
        n -= (size_t)written;
    }
    return 0;
}
static int puts_fd(int fd, const char *s) {
    return output(fd, s, strlen(s));
}
static size_t previous(const char *s, size_t pos) {
    if (!pos)
        return 0;
    pos--;
    while (pos && ((unsigned char)s[pos] & 0xc0) == 0x80)
        pos--;
    return pos;
}
static size_t following(const char *s, size_t pos) {
    if (!s[pos])
        return pos;
    pos++;
    while (((unsigned char)s[pos] & 0xc0) == 0x80)
        pos++;
    return pos;
}
/* Представляем управляющие символы видимо, никогда не отправляем их как ANSI. */
static size_t glyph(const char *s, char visible[16], size_t *bytes, size_t *columns) {
    unsigned char c = (unsigned char)*s;
    if (c < 32 || c == 127) {
        visible[0] = c == '\n' || c == '\t' || c == '\r' ? '\\' : '^';
        visible[1] = c == '\n'   ? 'n'
                     : c == '\t' ? 't'
                     : c == '\r' ? 'r'
                     : c == 127  ? '?'
                                 : (char)(c + 64);
        *bytes = 1;
        *columns = 2;
        return 2;
    }
    mbstate_t state = {0};
    wchar_t wc;
    size_t n = mbrtowc(&wc, s, strlen(s), &state);
    if (n == (size_t)-1 || n == (size_t)-2 || n == 0 || n > 15 || wcwidth(wc) < 0) {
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
    while (start < end) {
        char shown[16];
        size_t bytes, columns;
        glyph(s + start, shown, &bytes, &columns);
        start += bytes;
        width += columns;
    }
    return width;
}
static int visible_text(int fd, const char *s) {
    while (*s) {
        char shown[16];
        size_t bytes, columns;
        size_t n = glyph(s, shown, &bytes, &columns);
        (void)columns;
        if (output(fd, shown, n) < 0)
            return -1;
        s += bytes;
    }
    return 0;
}
static int redraw(Line *l) {
    struct winsize size;
    size_t columns = 80;
    if (ioctl(l->fd, TIOCGWINSZ, &size) == 0 && size.ws_col)
        columns = size.ws_col;
    /* Одна экранная строка с горизонтальной прокруткой не ломается при переносе. */
    size_t prompt_length = strlen(l->prompt);
    if (prompt_length + 2 > columns)
        prompt_length = columns > 2 ? columns - 2 : 0;
    size_t available = columns > prompt_length + 1 ? columns - prompt_length - 1 : 1;
    if (l->viewport > l->cursor)
        l->viewport = l->cursor;
    while (l->viewport < l->cursor && width_between(l->text, l->viewport, l->cursor) >= available)
        l->viewport = following(l->text, l->viewport);
    if (puts_fd(l->fd, "\r\033[2K") < 0 || output(l->fd, l->prompt, prompt_length) < 0)
        return -1;
    size_t used = 0, i = l->viewport;
    while (i < l->length) {
        char shown[16];
        size_t bytes, width;
        size_t n = glyph(l->text + i, shown, &bytes, &width);
        if (used + width > available)
            break;
        if (output(l->fd, shown, n) < 0)
            return -1;
        used += width;
        i += bytes;
    }
    size_t position = prompt_length + width_between(l->text, l->viewport, l->cursor);
    char movement[64];
    snprintf(movement, sizeof(movement), "\r\033[%zuC", position);
    return position ? puts_fd(l->fd, movement) : puts_fd(l->fd, "\r");
}
static int replace(Line *l, size_t start, size_t end, const char *text, size_t length) {
    if (length > SIZE_MAX - l->length - 1) {
        errno = ENOMEM;
        return -1;
    }
    size_t new_length = l->length - (end - start) + length;
    char *p = malloc(new_length + 1);
    if (!p)
        return -1;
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
/* 1=байт, 0=таймаут, -1=ошибка, -2=сигнал, -3=закрытие терминала. */
static int byte_read(int fd, unsigned char *c, int timeout) {
    struct pollfd p = {fd, POLLIN, 0};
    int ready = poll(&p, 1, timeout);
    if (ready < 0)
        return errno == EINTR ? -2 : -1;
    if (!ready)
        return 0;
    ssize_t n = read(fd, c, 1);
    if (n < 0)
        return errno == EINTR ? -2 : -1;
    return n ? 1 : -3;
}
enum { KEY_NONE = 256, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END, KEY_DELETE };
static int escape_key(int fd) {
    unsigned char c;
    int r = byte_read(fd, &c, 60);
    if (r <= 0)
        return r == -1 || r == -3 ? -1 : KEY_NONE;
    if (c != '[' && c != 'O')
        return KEY_NONE;
    char sequence[32];
    size_t n = 0;
    while (n + 1 < sizeof(sequence)) {
        r = byte_read(fd, &c, 60);
        if (r <= 0)
            return r == -1 || r == -3 ? -1 : KEY_NONE;
        sequence[n++] = (char)c;
        if (c >= 0x40 && c <= 0x7e)
            break;
    }
    sequence[n] = 0;
    if (!strcmp(sequence, "A"))
        return KEY_UP;
    if (!strcmp(sequence, "B"))
        return KEY_DOWN;
    if (!strcmp(sequence, "C"))
        return KEY_RIGHT;
    if (!strcmp(sequence, "D"))
        return KEY_LEFT;
    if (!strcmp(sequence, "H") || !strcmp(sequence, "1~") || !strcmp(sequence, "7~"))
        return KEY_HOME;
    if (!strcmp(sequence, "F") || !strcmp(sequence, "4~") || !strcmp(sequence, "8~"))
        return KEY_END;
    if (!strcmp(sequence, "3~"))
        return KEY_DELETE;
    return KEY_NONE;
}
static int complete(Line *l) {
    Completion result;
    if (completion_find(l->text, l->cursor, &result) < 0) {
        int saved = errno;
        if (puts_fd(l->fd, "\nmysh: completion: ") < 0 ||
            visible_text(l->fd, strerror(saved)) < 0 || puts_fd(l->fd, "\n") < 0)
            return -1;
        return 0;
    }
    int status = 0;
    if (result.replacement)
        status =
            replace(l, result.start, result.end, result.replacement, strlen(result.replacement));
    if (!status && result.count > 1) {
        status = puts_fd(l->fd, "\nMatches:\n");
        /* Слишком длинный список не должен бесконечно заполнять терминал. */
        size_t shown = result.count < 100 ? result.count : 100;
        for (size_t i = 0; !status && i < shown; i++) {
            if (puts_fd(l->fd, "  ") < 0 || visible_text(l->fd, result.matches[i]) < 0 ||
                puts_fd(l->fd, "\n") < 0)
                status = -1;
        }
        if (!status && result.count > shown) {
            char message[100];
            snprintf(message, sizeof(message), "... %zu more; type a longer prefix\n",
                     result.count - shown);
            status = puts_fd(l->fd, message);
        }
    } else if (!status && !result.count)
        status = puts_fd(l->fd, "\a");
    completion_free(&result);
    return status;
}
static int terminal_set(int fd, const struct termios *settings) {
    int result;
    do {
        result = tcsetattr(fd, TCSANOW, settings);
    } while (result < 0 && errno == EINTR);
    return result;
}
int editor_readline(const char *prompt, const History *history, char **line, int *signal_number,
                    void (*tick)(void *), void *context) {
    *line = NULL;
    *signal_number = 0;
    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return EDITOR_ERROR;
    struct termios saved, raw;
    if (tcgetattr(fd, &saved) < 0) {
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
    if (sigemptyset(&action.sa_mask) < 0)
        goto finish;
    for (; installed < sizeof(signals) / sizeof(*signals); installed++)
        if (sigaction(signals[installed], &action, &previous_actions[installed]) < 0)
            goto finish;
    raw = saved;
    raw.c_lflag &= (tcflag_t) ~(ICANON | ECHO | ECHONL | IEXTEN | ISIG);
    raw.c_iflag &= (tcflag_t) ~(IXON | ICRNL | INLCR | IGNCR);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (terminal_set(fd, &raw) < 0)
        goto finish;
    active = 1;
    l.text = malloc(1);
    if (!l.text)
        goto finish;
    l.text[0] = 0;
    if (redraw(&l) < 0)
        goto finish;
    for (;;) {
        if (tick)
            tick(context);
        if (pending_signal) {
            *signal_number = pending_signal;
            result = pending_signal == SIGINT ? EDITOR_CANCEL : EDITOR_SIGNAL;
            if (puts_fd(fd, "\n") < 0)
                result = EDITOR_ERROR;
            break;
        }
        if (resized) {
            resized = 0;
            if (redraw(&l) < 0)
                break;
        }
        unsigned char c;
        /* Bounded wait also catches signals delivered just before poll. */
        int r = byte_read(fd, &c, 100);
        if (r == -2 || r == 0)
            continue;
        if (r == -3) {
            result = EDITOR_EOF;
            break;
        }
        if (r < 0)
            break;
        int key = c == 27 ? escape_key(fd) : c;
        if (key < 0)
            break;
        if (key == '\r' || key == '\n') {
            if (replace(&l, l.length, l.length, "\n", 1) < 0)
                break;
            if (puts_fd(fd, "\n") < 0)
                break;
            *line = l.text;
            l.text = NULL;
            result = EDITOR_LINE;
            break;
        }
        if (key == 3 || key == 26) {
            if (puts_fd(fd, key == 3 ? "^C\n" : "^Z\n") < 0)
                break;
            result = EDITOR_CANCEL;
            break;
        }
        if (key == 4 && !l.length) {
            if (puts_fd(fd, "\n") < 0)
                break;
            result = EDITOR_EOF;
            break;
        }
        if (key == KEY_UP || key == KEY_DOWN) {
            if (history && history->count) {
                if (key == KEY_UP && selected) {
                    if (selected == history->count) {
                        free(draft);
                        draft = strdup(l.text);
                        if (!draft)
                            break;
                    }
                    selected--;
                    if (set_line(&l, history_get(history, selected)) < 0)
                        break;
                } else if (key == KEY_DOWN && selected < history->count) {
                    selected++;
                    if (set_line(&l, selected == history->count
                                         ? draft
                                         : history_get(history, selected)) < 0)
                        break;
                }
            }
        } else if (key == KEY_LEFT)
            l.cursor = previous(l.text, l.cursor);
        else if (key == KEY_RIGHT)
            l.cursor = following(l.text, l.cursor);
        else if (key == KEY_HOME || key == 1) {
            l.cursor = 0;
            l.viewport = 0;
        } else if (key == KEY_END || key == 5)
            l.cursor = l.length;
        else if (key == 127 || key == 8) {
            if (l.cursor && replace(&l, previous(l.text, l.cursor), l.cursor, "", 0) < 0)
                break;
        } else if (key == KEY_DELETE || key == 4) {
            if (l.cursor < l.length &&
                replace(&l, l.cursor, following(l.text, l.cursor), "", 0) < 0)
                break;
        } else if (key == 21) {
            if (replace(&l, 0, l.cursor, "", 0) < 0)
                break;
        } else if (key == 11) {
            if (replace(&l, l.cursor, l.length, "", 0) < 0)
                break;
        } else if (key == '\t') {
            if (complete(&l) < 0)
                break;
        } else if (key >= 32 && key < 256) {
            char byte = (char)key;
            if (replace(&l, l.cursor, l.cursor, &byte, 1) < 0)
                break;
        } else if (key != KEY_NONE && puts_fd(fd, "\a") < 0)
            break;
        if (redraw(&l) < 0)
            break;
    }
finish:
    failure = errno;
    if (active && terminal_set(fd, &saved) < 0) {
        failure = errno;
        result = EDITOR_ERROR;
    }
    while (installed) {
        installed--;
        if (sigaction(signals[installed], &previous_actions[installed], NULL) < 0) {
            failure = errno;
            result = EDITOR_ERROR;
        }
    }
    if (close(fd) < 0) {
        failure = errno;
        result = EDITOR_ERROR;
    }
    free(l.text);
    free(draft);
    if (result == EDITOR_ERROR) {
        free(*line);
        *line = NULL;
    }
    errno = failure;
    return result;
}
