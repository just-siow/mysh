/* Created files use 0666 filtered by umask; redirects override pipe endpoints. */
#include "redir.h"
#include "util.h"
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
int fd_close(int fd) {
    if (fd < 0)
        return 0;
    if (close(fd) < 0)
        return syserror("close");
    return 0;
}
int fd_dup2(int from, int to) {
    int r;
    do {
        r = dup2(from, to);
    } while (r < 0 && errno == EINTR);
    return r < 0 ? syserror("dup2") : 0;
}
int redirect_apply(const Redirect *r) {
    for (; r; r = r->next) {
        int flags =
            r->kind == IN ? O_RDONLY : O_WRONLY | O_CREAT | (r->kind == APP ? O_APPEND : O_TRUNC);
        int fd;
        do {
            fd = open(r->path, flags, 0666);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0)
            return syserror(r->path);
        int target = r->kind == IN ? 0 : 1;
        if (fd_dup2(fd, target)) {
            fd_close(fd);
            return 1;
        }
        if (fd != target && fd_close(fd))
            return 1;
    }
    return 0;
}
int redirect_save(int s[2]) {
    for (int i = 0; i < 2; i++) {
        do {
            s[i] = dup(i);
        } while (s[i] < 0 && errno == EINTR);
        if (s[i] < 0) {
            if (i)
                fd_close(s[0]);
            return syserror("dup");
        }
    }
    return 0;
}
int redirect_restore(int s[2]) {
    int result = 0;
    if (fflush(stdout) == EOF) {
        syserror("stdout");
        clearerr(stdout);
        result = 1;
    }
    for (int i = 0; i < 2; i++) {
        if (fd_dup2(s[i], i))
            result = 1;
        if (fd_close(s[i]))
            result = 1;
    }
    return result;
}
