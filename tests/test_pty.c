/* Интерактивные C-тесты через управляющий псевдотерминал Linux/POSIX. */
#define _XOPEN_SOURCE 700
#include "test_common.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    pid_t pid;
    int fd;
    char pending[16384], last[16384];
} Terminal;
static void expect(Terminal *t, const char *needle) {
    struct timespec start, now;
    require(clock_gettime(CLOCK_MONOTONIC, &start) == 0, "clock");
    for (;;) {
        char *match = strstr(t->pending, needle);
        if (match) {
            size_t length = (size_t)(match - t->pending) + strlen(needle);
            memcpy(t->last, t->pending, length);
            t->last[length] = 0;
            memmove(t->pending, t->pending + length, strlen(t->pending + length) + 1);
            return;
        }
        require(clock_gettime(CLOCK_MONOTONIC, &now) == 0, "clock");
        if (now.tv_sec - start.tv_sec >= 8) {
            fprintf(stderr, "Expected [%s], received [%s]\n", needle, t->pending);
            if (kill(t->pid, SIGKILL) < 0 && errno != ESRCH)
                perror("kill");
            require(0, "PTY timeout");
        }
        struct pollfd pollfd = {t->fd, POLLIN, 0};
        int ready = poll(&pollfd, 1, 100);
        if (ready < 0 && errno == EINTR)
            continue;
        require(ready >= 0, "poll PTY");
        if (!ready)
            continue;
        size_t used = strlen(t->pending);
        require(used + 1 < sizeof(t->pending), "PTY output overflow");
        ssize_t n = read(t->fd, t->pending + used, sizeof(t->pending) - used - 1);
        if (n < 0 && errno == EINTR)
            continue;
        require(n > 0, "PTY closed unexpectedly");
        t->pending[used + (size_t)n] = 0;
    }
}
static Terminal open_terminal(const char *path) {
    Terminal t = {0};
    t.fd = posix_openpt(O_RDWR | O_NOCTTY);
    require(t.fd >= 0, "posix_openpt");
    require(grantpt(t.fd) == 0 && unlockpt(t.fd) == 0, "grantpt/unlockpt");
    char *name = ptsname(t.fd);
    require(name != NULL, "ptsname");
    require(fflush(NULL) == 0, "fflush");
    t.pid = fork();
    require(t.pid >= 0, "fork PTY");
    if (!t.pid) {
        if (setsid() < 0)
            _exit(125);
        int slave = open(name, O_RDWR); /* First terminal open makes it controlling. */
        if (slave < 0 || dup2(slave, 0) < 0 || dup2(slave, 1) < 0 || dup2(slave, 2) < 0)
            _exit(125);
        close(slave);
        close(t.fd);
        execl(path, path, (char *)NULL);
        _exit(127);
    }
    expect(&t, "mysh$ ");
    return t;
}
static void command(Terminal *t, const char *s) {
    write_all(t->fd, s);
    write_all(t->fd, "\n");
    expect(t, "mysh$ ");
}
static void contains(const Terminal *t, const char *s) {
    if (!strstr(t->last, s))
        fprintf(stderr, "Expected [%s] in [%s]\n", s, t->last);
    require(strstr(t->last, s) != NULL, "terminal output mismatch");
}
static void close_terminal(Terminal *t) {
    if (t->pid) {
        write_all(t->fd, "exit 0\nexit 0\n");
        require(wait_timeout(t->pid, 8) == 0, "PTY shell exit");
    }
    require(close(t->fd) == 0, "close PTY");
}
static void stop_bg_fg(const char *path) {
    Terminal t = open_terminal(path);
    write_all(t.fd, "sleep 20 | cat\n");
    sleep_ms(150);
    write_all(t.fd, "\032");
    expect(&t, "mysh$ ");
    contains(&t, "Stopped");
    command(&t, "jobs");
    contains(&t, "Stopped");
    command(&t, "bg %+");
    command(&t, "jobs");
    contains(&t, "Running");
    write_all(t.fd, "fg %+\n");
    sleep_ms(150);
    write_all(t.fd, "\003");
    expect(&t, "mysh$ ");
    command(&t, "jobs");
    require(!strstr(t.last, "Running"), "job survived Ctrl-C");
    command(&t, "echo alive");
    contains(&t, "alive\r\n");
    close_terminal(&t);
}
static void prompt_signals(const char *path) {
    Terminal t = open_terminal(path);
    write_all(t.fd, "\003");
    expect(&t, "mysh$ ");
    write_all(t.fd, "\032");
    expect(&t, "mysh$ ");
    command(&t, "echo x |");
    contains(&t, "mysh: syntax:");
    command(&t, "echo fine");
    contains(&t, "fine\r\n");
    close_terminal(&t);
}
static void background_reader(const char *path) {
    Terminal t = open_terminal(path);
    command(&t, "cat &");
    sleep_ms(150);
    command(&t, "jobs");
    contains(&t, "Stopped");
    write_all(t.fd, "fg\n");
    sleep_ms(100);
    write_all(t.fd, "terminal-input\n");
    expect(&t, "terminal-input\r\n");
    write_all(t.fd, "\004");
    expect(&t, "mysh$ ");
    close_terminal(&t);
}
static void continuation(const char *path) {
    Terminal t = open_terminal(path);
    write_all(t.fd, "echo hello\\\n");
    expect(&t, "> ");
    write_all(t.fd, "world\n");
    expect(&t, "mysh$ ");
    contains(&t, "helloworld\r\n");
    write_all(t.fd, "echo \"first\n");
    expect(&t, "> ");
    write_all(t.fd, "second\"\n");
    expect(&t, "mysh$ ");
    contains(&t, "first\r\nsecond\r\n");
    close_terminal(&t);
}
static void markers(const char *path) {
    Terminal t = open_terminal(path);
    command(&t, "sleep 20 &");
    command(&t, "sleep 20 &");
    command(&t, "jobs");
    contains(&t, "[2]+");
    contains(&t, "[1]-");
    command(&t, "kill -TERM %- %+");
    command(&t, "wait");
    command(&t, "sleep 20 &");
    contains(&t, "[1]");
    command(&t, "kill %1");
    command(&t, "wait");
    close_terminal(&t);
}
static void exit_warning(const char *path) {
    Terminal t = open_terminal(path);
    write_all(t.fd, "sleep 20\n");
    sleep_ms(100);
    write_all(t.fd, "\032");
    expect(&t, "mysh$ ");
    command(&t, "exit");
    contains(&t, "stopped jobs");
    write_all(t.fd, "exit 7\n");
    require(wait_timeout(t.pid, 8) == 7, "second exit status");
    t.pid = 0;
    close_terminal(&t);
}
static void idle_reaping(const char *path) {
    Terminal t = open_terminal(path);
    command(&t, "sleep 0.05 &");
    sleep_ms(400);
    char file[128];
    snprintf(file, sizeof(file), "/proc/%ld/task/%ld/children", (long)t.pid, (long)t.pid);
    char *children = read_file(file);
    require(strspn(children, " \n\t") == strlen(children), "unreaped child at prompt");
    free(children);
    command(&t, "echo tick");
    contains(&t, "Done");
    close_terminal(&t);
}
int main(int argc, char **argv) {
    long repeats = 1;
    if (argc == 2) {
        char *end;
        repeats = strtol(argv[1], &end, 10);
        require(*argv[1] && !*end && repeats > 0 && repeats <= 100, "repeat count 1..100");
    } else
        require(argc == 1, "usage: test-pty [repeat-count]");
    char *path = shell_path();
    for (long i = 0; i < repeats; i++) {
        stop_bg_fg(path);
        prompt_signals(path);
        background_reader(path);
        continuation(path);
        markers(path);
        exit_warning(path);
        idle_reaping(path);
        printf("PASS: 7 PTY groups (C), repetition %ld/%ld\n", i + 1, repeats);
        fflush(stdout);
    }
    free(path);
    return 0;
}
