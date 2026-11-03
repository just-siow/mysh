/* Checked allocation and diagnostics shared by modules. */
#ifndef UTIL_H
#define UTIL_H
#include <stddef.h>
void *mem(size_t n);
void *resize(void *p, size_t n);
char *copy(const char *s);
void error(const char *where, const char *message);
int syserror(const char *where);
void print_quoted(const char *s);
#endif
