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
#include <time.h>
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
/* Reconcile fast signal transitions before a following jobs command.
   A trapped/ignored signal must not make kill wait indefinitely. */
static void settle_signals(Jobs *j, Job **targets, size_t count, int sig) {
    int stopping = sig == SIGSTOP || sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU;
    int ending = sig == SIGTERM || sig == SIGHUP || sig == SIGKILL;
    if (!stopping && !ending)
        return;
    for (int attempt = 0; attempt < 100; attempt++) {
        jobs_poll(j);
        int pending = 0;
        for (size_t i = 0; i < count; i++) {
            int state = job_state(targets[i]);
            if (ending ? state != 2 : state == 0)
                pending = 1;
        }
        if (!pending)
            return;
        struct timespec delay = {0, 2000000};
        while (nanosleep(&delay, &delay) < 0 && errno == EINTR) {
        }
    }
    jobs_poll(j);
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
        Job **targets = mem((c - i) * sizeof(*targets));
        size_t target_count = 0;
        jobs_poll(j);
        for (; i < c; i++) {
            pid_t pid;
            Job *target_job = NULL;
            long n;
            if (a[i][0] == '%') {
                Job *p = jobs_find(j, a[i]);
                if (!p) {
                    error(name, "no such job");
                    result = 1;
                    continue;
                }
                pid = -p->pgid;
                target_job = p;
            } else if (!number(a[i], &n) || n < INT_MIN || n > INT_MAX) {
                result = usage(name);
                continue;
            } else
                pid = (pid_t)n;
            if (kill(pid, sig) < 0) {
                result = syserror(name);
                continue;
            }
            if (target_job)
                targets[target_count++] = target_job;
            if (target_job && (sig == SIGTERM || sig == SIGHUP)) {
                /* A stopped process cannot act on TERM until continued. */
                if (kill(pid, SIGCONT) < 0 && errno != ESRCH)
                    result = syserror(name);
                for (size_t k = 0; k < target_job->count; k++)
                    target_job->procs[k].stopped = 0;
            } else if (target_job && sig == SIGCONT)
                for (size_t k = 0; k < target_job->count; k++)
                    target_job->procs[k].stopped = 0;
        }
        settle_signals(j, targets, target_count, sig);
        free(targets);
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
