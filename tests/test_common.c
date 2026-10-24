/* Только C/POSIX: fork/execvp вместо запуска через сторонний язык. */
#include "test_common.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void require(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(1);
    }
}
void sleep_ms(long milliseconds) {
    struct timespec delay = {milliseconds / 1000, milliseconds % 1000 * 1000000};
    while (nanosleep(&delay, &delay) < 0)
        require(errno == EINTR, "nanosleep");
}
void write_all(int fd, const char *text) {
    size_t left = strlen(text);
    while (left) {
        ssize_t n = write(fd, text, left);
        if (n < 0 && errno == EINTR)
            continue;
        require(n > 0, "write");
        text += n;
        left -= (size_t)n;
    }
}
int wait_timeout(pid_t pid, int seconds) {
    for (int i = 0; i < seconds * 100; i++) {
        int status;
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid)
            return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        if (r < 0 && errno == EINTR)
            continue;
        require(r >= 0, "waitpid");
        sleep_ms(10);
    }
    if (kill(-pid, SIGKILL) < 0 && errno != ESRCH)
        perror("kill group");
    if (kill(pid, SIGKILL) < 0 && errno != ESRCH)
        perror("kill child");
    while (waitpid(pid, NULL, 0) < 0)
        require(errno == EINTR, "wait after timeout");
    require(0, "process timeout");
    return 1;
}
static char *read_stream(FILE *f) {
    require(fseek(f, 0, SEEK_END) == 0, "seek end");
    long length = ftell(f);
    require(length >= 0, "ftell");
    require(fseek(f, 0, SEEK_SET) == 0, "rewind");
    char *s = malloc((size_t)length + 1);
    require(s != NULL, "malloc");
    require(fread(s, 1, (size_t)length, f) == (size_t)length, "fread");
    s[length] = 0;
    return s;
}
char *read_file(const char *path) {
    FILE *f = fopen(path, "r");
    require(f != NULL, path);
    /* /proc pseudo-files do not have a meaningful seekable length. */
    size_t n = 0, capacity = 256;
    char *s = malloc(capacity);
    require(s != NULL, "malloc");
    int c;
    while ((c = fgetc(f)) != EOF) {
        if (n + 1 == capacity) {
            capacity *= 2;
            char *p = realloc(s, capacity);
            require(p != NULL, "realloc");
            s = p;
        }
        s[n++] = (char)c;
    }
    require(!ferror(f), "read file");
    require(fclose(f) == 0, "close file");
    s[n] = 0;
    return s;
}
Result run_program(char *const argv[], const char *input, const char *cwd, int seconds) {
    FILE *in = tmpfile(), *out = tmpfile(), *err = tmpfile();
    require(in && out && err, "tmpfile");
    if (input)
        require(fputs(input, in) >= 0, "write input");
    require(fflush(in) == 0 && fseek(in, 0, SEEK_SET) == 0, "prepare input");
    require(fflush(NULL) == 0, "flush before fork");
    pid_t pid = fork();
    require(pid >= 0, "fork");
    if (pid == 0) {
        if (setpgid(0, 0) < 0 || (cwd && chdir(cwd) < 0))
            _exit(125);
        if (dup2(fileno(in), 0) < 0 || dup2(fileno(out), 1) < 0 || dup2(fileno(err), 2) < 0)
            _exit(125);
        if (fclose(in) || fclose(out) || fclose(err))
            _exit(125);
        execvp(argv[0], argv);
        perror(argv[0]);
        _exit(127);
    }
    if (setpgid(pid, pid) < 0)
        require(errno == EACCES || errno == ESRCH, "setpgid");
    int status = wait_timeout(pid, seconds);
    Result r = {read_stream(out), read_stream(err), status};
    require(fclose(in) == 0 && fclose(out) == 0 && fclose(err) == 0, "close capture");
    return r;
}
void result_free(Result *r) {
    free(r->out);
    free(r->err);
    *r = (Result){0};
}
char *shell_path(void) {
    size_t size = 256;
    char *cwd = NULL;
    for (;;) {
        char *buffer = realloc(cwd, size);
        require(buffer != NULL, "allocate cwd");
        cwd = buffer;
        if (getcwd(cwd, size))
            break;
        require(errno == ERANGE, "getcwd");
        size *= 2;
    }
    size_t n = strlen(cwd);
    char *path = realloc(cwd, n + 6);
    require(path != NULL, "realloc path");
    memcpy(path + n, "/mysh", 6);
    return path;
}
