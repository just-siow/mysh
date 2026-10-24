/* Builtins execute in parent, except pipeline/subshell/background contexts. */
#include "builtins.h"
#include "util.h"
#include <unistd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <limits.h>
int builtin_known(const char *s) {
    const char *names[] = {"cd", "pwd", "echo", "help", "exit", "jobs",
                           "fg", "bg",  "kill", "wait", NULL};
    for (int i = 0; names[i]; i++)
        if (!strcmp(s, names[i]))
            return 1;
    return 0;
}
static int usage(const char *s) {
    error(s, "invalid arguments");
    return 2;
}
static int number(const char *s, long *n) {
    char *e;
    errno = 0;
    *n = strtol(s, &e, 10);
    return !errno && e != s && !*e;
}
static int signal_number(const char *s) {
    long n;
    if (number(s, &n))
        return n >= 0 && n < 128 ? (int)n : -1;
    if (!strncmp(s, "SIG", 3))
        s += 3;
    struct {
        const char *name;
        int value;
    } names[] = {{"HUP", SIGHUP},       {"INT", SIGINT},   {"QUIT", SIGQUIT}, {"ILL", SIGILL},
                 {"ABRT", SIGABRT},     {"FPE", SIGFPE},   {"KILL", SIGKILL}, {"SEGV", SIGSEGV},
                 {"PIPE", SIGPIPE},     {"ALRM", SIGALRM}, {"TERM", SIGTERM}, {"USR1", SIGUSR1},
                 {"USR2", SIGUSR2},     {"CHLD", SIGCHLD}, {"CONT", SIGCONT}, {"STOP", SIGSTOP},
                 {"TSTP", SIGTSTP},     {"TTIN", SIGTTIN}, {"TTOU", SIGTTOU}, {"BUS", SIGBUS},
                 {"TRAP", SIGTRAP},     {"URG", SIGURG},   {"XCPU", SIGXCPU}, {"XFSZ", SIGXFSZ},
                 {"VTALRM", SIGVTALRM}, {"PROF", SIGPROF}, {NULL, 0}};
    for (int i = 0; names[i].name; i++)
        if (!strcmp(s, names[i].name))
            return names[i].value;
    return -1;
}
int builtin_run(Shell *sh, char **a, size_t c) {
    const char *name = a[0];
    Jobs *j = &sh->jobs;
    if (!strcmp(name, "cd")) {
        if (c > 2 || (c == 2 && !strcmp(a[1], "-")))
            return usage(name);
        const char *p = c == 2 ? a[1] : getenv("HOME");
        if (!p) {
            error(name, "HOME is not set");
            return 1;
        }
        return chdir(p) < 0 ? syserror(name) : 0;
    }
    if (!strcmp(name, "pwd")) {
        if (c != 1)
            return usage(name);
        size_t size = 256;
        char *p = NULL;
        for (;;) {
            p = resize(p, size);
            if (getcwd(p, size))
                break;
            if (errno != ERANGE) {
                free(p);
                return syserror(name);
            }
            size *= 2;
        }
        int r = puts(p);
        free(p);
        return r == EOF ? syserror(name) : 0;
    }
    if (!strcmp(name, "echo")) {
        int no = c > 1 && !strcmp(a[1], "-n");
        size_t start = no ? 2 : 1;
        for (size_t i = start; i < c; i++) {
            if (i > start && putchar(' ') == EOF)
                return syserror(name);
            if (fputs(a[i], stdout) == EOF)
                return syserror(name);
        }
        if (!no && putchar('\n') == EOF)
            return syserror(name);
        return 0;
    }
    if (!strcmp(name, "help")) {
        if (c != 1)
            return usage(name);
        return puts("cd [dir] - change directory\npwd - current directory\necho [-n] [args] - "
                    "print arguments\nhelp - this help\nexit [code] - exit shell\njobs - list "
                    "jobs\nfg [%n] - foreground job\nbg [%n] - continue job\nkill [-s "
                    "SIGNAL|-SIGNAL] target ... - send signal\nwait [pid|%n] - wait for jobs") < 0
                   ? syserror(name)
                   : 0;
    }
    if (!strcmp(name, "exit")) {
        if (c > 2)
            return usage(name);
        long n = sh->status;
        if (c == 2 && !number(a[1], &n)) {
            error(name, "numeric argument required");
            n = 2;
        }
        if (jobs_stopped(j) && !sh->exit_warned) {
            sh->exit_warned = 1;
            error(name, "there are stopped jobs; repeat exit to leave");
            return 1;
        }
        sh->exiting = 1;
        sh->exit_code = (int)((n % 256 + 256) % 256);
        return sh->exit_code;
    }
    if (!strcmp(name, "jobs")) {
        if (c != 1)
            return usage(name);
        jobs_print(j, 0);
        return 0;
    }
    if (!strcmp(name, "fg") || !strcmp(name, "bg")) {
        if (c > 2 || (c == 2 && a[1][0] != '%'))
            return usage(name);
        if (!j->interactive) {
            error(name, "job control is disabled");
            return 1;
        }
        jobs_poll(j);
        Job *p = jobs_find(j, c == 2 ? a[1] : NULL);
        if (!p || job_state(p) == 2) {
            error(name, "no such job");
            return 1;
        }
        int fg = !strcmp(name, "fg");
        if (fg) {
            if (puts(p->label) == EOF || fflush(stdout) == EOF)
                return syserror(name);
            if (jobs_terminal(j, p->pgid))
                return 1;
            if (p->has_modes && tcsetattr(j->tty, TCSADRAIN, &p->modes) < 0) {
                syserror("tcsetattr");
                jobs_terminal(j, j->shell_pgid);
                return 1;
            }
        }
        if (kill(-p->pgid, SIGCONT) < 0) {
            if (fg)
                jobs_terminal(j, j->shell_pgid);
            return syserror(name);
        }
        jobs_resume(j, p);
        p->background = !fg;
        return fg ? jobs_wait(j, p, 1) : 0;
    }
    if (!strcmp(name, "kill")) {
        int sig = SIGTERM;
        size_t i = 1;
        if (i < c && !strcmp(a[i], "-s")) {
            if (i + 1 >= c)
                return usage(name);
            sig = signal_number(a[i + 1]);
            i += 2;
        } else if (i < c && a[i][0] == '-')
            sig = signal_number(a[i++] + 1);
        if (sig < 0 || i == c)
            return usage(name);
        int result = 0;
        jobs_poll(j);
        for (; i < c; i++) {
            pid_t pid;
            long n;
            if (a[i][0] == '%') {
                Job *p = jobs_find(j, a[i]);
                if (!p) {
                    error(name, "no such job");
                    result = 1;
                    continue;
                }
                pid = -p->pgid;
            } else if (!number(a[i], &n) || n < INT_MIN || n > INT_MAX) {
                result = usage(name);
                continue;
            } else
                pid = (pid_t)n;
            if (kill(pid, sig) < 0)
                result = syserror(name);
        }
        return result;
    }
    if (!strcmp(name, "wait")) {
        if (c > 2)
            return usage(name);
        jobs_poll(j);
        if (c == 2) {
            Job *p = jobs_find(j, a[1]);
            if (!p) {
                error(name, "not a child job");
                return 127;
            }
            return jobs_wait(j, p, 0);
        }
        Job *p = j->head;
        while (p) {
            Job *next = p->next;
            if (job_state(p) != 1)
                (void)jobs_wait(j, p, 0);
            p = next;
        }
        return 0;
    }
    return 127;
}
