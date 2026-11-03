/* Created files use 0666 filtered by umask; redirects override pipe endpoints. */
#include "redir.h"
#include "util.h"
#include "expand.h"
#include <stdlib.h>
#include <string.h>
#include <limits.h>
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
/* Unlinked regular files avoid blocking when a here-doc exceeds pipe capacity. */
static int here_file(const char *text, int newline) {
    char path[] = "/tmp/mysh-here-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        syserror("here-document");
        return -1;
    }
    if (unlink(path) < 0) {
        syserror("unlink");
        close(fd);
        return -1;
    }
    size_t left = strlen(text);
    while (left) {
        ssize_t n = write(fd, text, left);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            syserror("here-document write");
            close(fd);
            return -1;
        }
        text += n;
        left -= (size_t)n;
    }
    if (newline) {
        ssize_t n;
        do {
            n = write(fd, "\n", 1);
        } while (n < 0 && errno == EINTR);
        if (n != 1) {
            syserror("here-string write");
            close(fd);
            return -1;
        }
    }
    if (lseek(fd, 0, SEEK_SET) < 0) {
        syserror("lseek");
        close(fd);
        return -1;
    }
    return fd;
}
int redirect_apply(const Redirect *r, int status) {
    for (; r; r = r->next) {
        if (r->kind == DUP_IN || r->kind == DUP_OUT) {
            if (!strcmp(r->path, "-")) {
                if (close(r->fd) < 0 && errno != EBADF)
                    return syserror("close");
            } else if (fd_dup2(atoi(r->path), r->fd))
                return 1;
            continue;
        }
        char *word = r->kind == HEREDOC
                         ? (r->expand_body ? expand_body(r->body, status) : copy(r->body))
                         : expand_status(r->path, r->status, status);
        int fd;
        if (r->kind == HEREDOC || r->kind == HERESTRING)
            fd = here_file(word, r->kind == HERESTRING);
        else {
            int flags = r->kind == IN ? O_RDONLY
                                      : O_WRONLY | O_CREAT | (r->kind == APP ? O_APPEND : O_TRUNC);
            do {
                fd = open(word, flags, 0666);
            } while (fd < 0 && errno == EINTR);
            if (fd < 0)
                syserror(word);
        }
        free(word);
        if (fd < 0)
            return 1;
        if (fd_dup2(fd, r->fd)) {
            fd_close(fd);
            return 1;
        }
        if (fd != r->fd && fd_close(fd))
            return 1;
    }
    return 0;
}
int redirect_save(const Redirect *r, SavedFd **saved) {
    *saved = NULL;
    /* Backups must not collide with any target OR duplication source. */
    int high = 10;
    for (const Redirect *p = r; p; p = p->next) {
        if (p->fd >= high)
            high = p->fd;
        if ((p->kind == DUP_IN || p->kind == DUP_OUT) && strcmp(p->path, "-")) {
            int source = atoi(p->path);
            if (source > high)
                high = source;
        }
    }
    if (high == INT_MAX) {
        errno = EMFILE;
        return syserror("descriptor backup");
    }
    if (fflush(NULL) == EOF)
        return syserror("flush");
    for (; r; r = r->next) {
        SavedFd *p = *saved;
        while (p && p->target != r->fd)
            p = p->next;
        if (p)
            continue;
        int fd;
        do {
            fd = fcntl(r->fd, F_DUPFD_CLOEXEC, high + 1);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0 && errno != EBADF) {
            syserror("descriptor backup");
            redirect_restore(*saved);
            *saved = NULL;
            return 1;
        }
        p = mem(sizeof(*p));
        p->target = r->fd;
        p->saved = fd;
        p->flags = fd < 0 ? 0 : fcntl(r->fd, F_GETFD);
        p->next = *saved;
        *saved = p;
    }
    return 0;
}
int redirect_restore(SavedFd *saved) {
    int result = 0;
    if (fflush(NULL) == EOF)
        result = 1;
    clearerr(stdout);
    clearerr(stderr);
    while (saved) {
        SavedFd *next = saved->next;
        if (saved->saved < 0) {
            if (close(saved->target) < 0 && errno != EBADF)
                result = syserror("close");
        } else {
            if (fd_dup2(saved->saved, saved->target))
                result = 1;
            else if (fcntl(saved->target, F_SETFD, saved->flags) < 0)
                result = syserror("restore descriptor flags");
            if (fd_close(saved->saved))
                result = 1;
        }
        free(saved);
        saved = next;
    }
    return result;
}
