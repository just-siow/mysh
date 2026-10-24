/* Builtin dispatch and shell state mutation. */
#ifndef BUILTINS_H
#define BUILTINS_H
#include "exec.h"
int builtin_known(const char *name);
int builtin_run(Shell *sh, char **argv, size_t argc);
#endif
