/* Ordered redirections and save/restore for parent builtins. */
#ifndef REDIR_H
#define REDIR_H
#include "parser.h"
int redirect_apply(const Redirect *r);
int redirect_save(int saved[2]);
int redirect_restore(int saved[2]);
int fd_close(int fd);
int fd_dup2(int from, int to);
#endif
