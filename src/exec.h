/* Executor consumes only AST, never source text or tokens. */
#ifndef EXEC_H
#define EXEC_H
#include "parser.h"
#include "jobs.h"
typedef struct {
    Jobs jobs;
    int status, exiting, exit_code, exit_warned;
    pid_t group;
} Shell;
int execute(Shell *sh, const Node *n);
#endif
