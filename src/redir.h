/* Ordered redirections and save/restore for parent builtins. */
#ifndef REDIR_H
#define REDIR_H
#include "parser.h"
typedef struct SavedFd {
    int target, saved, flags;
    struct SavedFd *next;
} SavedFd;
int redirect_apply(const Redirect *r, int status);
int redirect_save(const Redirect *r, SavedFd **saved);
int redirect_restore(SavedFd *saved);
int fd_close(int fd);
int fd_dup2(int from, int to);
#endif
