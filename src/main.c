/* Physical line reader and full parse-before-execute command loop. */
#include "lexer.h"
#include "parser.h"
#include "exec.h"
#include "util.h"
#include "signals.h"
#include <unistd.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
/* Byte-at-a-time reads deliberately avoid stdio read-ahead stealing child stdin. */
static int read_line(Shell *sh, char **out) {
    size_t n = 0, cap = 128;
    char *s = mem(cap);
    for (;;) {
        if (signals_child_changed())
            jobs_poll(&sh->jobs);
        int sig = signals_interrupt();
        if (sig && sh->jobs.interactive) {
            if (tcflush(0, TCIFLUSH) < 0)
                syserror("tcflush");
            free(s);
            sh->status = 128 + sig;
            return -2;
        }
        struct pollfd p = {STDIN_FILENO, POLLIN, 0};
        int ready = poll(&p, 1, 100);
        if (ready < 0) {
            if (errno == EINTR) {
                jobs_poll(&sh->jobs);
                continue;
            }
            free(s);
            return -1;
        }
        if (!ready) {
            jobs_poll(&sh->jobs);
            continue;
        }
        char c;
        ssize_t r = read(0, &c, 1);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            free(s);
            return -1;
        }
        if (!r) {
            if (!n) {
                free(s);
                *out = NULL;
                return 0;
            }
            break;
        }
        if (!c) {
            free(s);
            errno = EINVAL;
            return -1;
        }
        if (n + 2 > cap) {
            cap *= 2;
            s = resize(s, cap);
        }
        s[n++] = c;
        if (c == '\n')
            break;
    }
    s[n] = 0;
    *out = s;
    return 1;
}
static int process(Shell *sh, const char *text, int dump, int *syntax_error) {
    Tokens t = lex(text);
    if (t.error) {
        *syntax_error = 1;
        error("syntax", t.error);
        tokens_free(&t);
        return 2;
    }
    char *err = NULL;
    Node *n = parse(&t, &err);
    if (err) {
        *syntax_error = 1;
        error("syntax", err);
        free(err);
        tokens_free(&t);
        return 2;
    }
    if (dump == 1)
        tokens_dump(&t);
    else if (dump == 2)
        node_dump(n, 0);
    else
        execute(sh, n);
    node_free(n);
    tokens_free(&t);
    return dump ? 0 : sh->status;
}
int main(int argc, char **argv) {
    const char *command = NULL;
    int dump = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c") && i + 1 < argc && !command)
            command = argv[++i];
        else if (!strcmp(argv[i], "--dump-tokens") && !dump)
            dump = 1;
        else if (!strcmp(argv[i], "--dump-ast") && !dump)
            dump = 2;
        else {
            error("usage", "mysh [--dump-tokens|--dump-ast] [-c command]");
            return 2;
        }
    }
    Shell sh = {0};
    if (jobs_init(&sh.jobs, !command && isatty(0)))
        return 1;
    int status = 0, syntax_error = 0;
    if (command)
        status = process(&sh, command, dump, &syntax_error);
    else
        while (!sh.exiting) {
            jobs_poll(&sh.jobs);
            if (sh.jobs.interactive && signals_prompt(1)) {
                status = 1;
                break;
            }
            if (sh.jobs.interactive) {
                jobs_print(&sh.jobs, 1);
                fputs("mysh$ ", stdout);
                fflush(stdout);
            }
            char *line = NULL;
            int r = read_line(&sh, &line);
            if (r == -2) {
                status = sh.status;
                putchar('\n');
                continue;
            }
            if (r < 0) {
                status = syserror("read");
                break;
            }
            if (!r)
                break;
            for (;;) {
                Tokens t = lex(line);
                int more = t.incomplete;
                /* Noninteractive unclosed quotes are errors; escaped newlines continue. */
                if (!sh.jobs.interactive && t.error && strcmp(t.error, "line continuation"))
                    more = 0;
                tokens_free(&t);
                if (!more)
                    break;
                if (sh.jobs.interactive) {
                    fputs("> ", stdout);
                    fflush(stdout);
                }
                char *extra = NULL;
                r = read_line(&sh, &extra);
                if (r <= 0) {
                    free(extra);
                    break;
                }
                size_t a = strlen(line), b = strlen(extra);
                line = resize(line, a + b + 1);
                memcpy(line + a, extra, b + 1);
                free(extra);
            }
            if (r == -2) {
                free(line);
                status = sh.status;
                putchar('\n');
                continue;
            }
            if (sh.jobs.interactive && signals_prompt(0)) {
                free(line);
                status = 1;
                break;
            }
            /* Newline terminates a list, but redundant empty physical lines are valid. */
            size_t len = strlen(line);
            if (len && line[len - 1] == '\n')
                line[len - 1] = 0;
            syntax_error = 0;
            status = process(&sh, line, dump, &syntax_error);
            sh.status = status;
            free(line);
            if (syntax_error && !sh.jobs.interactive)
                break;
        }
    if (sh.exiting)
        status = sh.exit_code;
    jobs_destroy(&sh.jobs, 1);
    return status;
}
