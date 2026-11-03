/* Allocation failures terminate cleanly instead of dereferencing NULL. */
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
void *mem(size_t n) {
    void *p = calloc(1, n);
    if (!p) {
        perror("mysh: memory");
        exit(1);
    }
    return p;
}
void *resize(void *p, size_t n) {
    void *q = realloc(p, n);
    if (!q) {
        perror("mysh: memory");
        exit(1);
    }
    return q;
}
char *copy(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = mem(n);
    memcpy(p, s, n);
    return p;
}
void error(const char *w, const char *m) {
    fprintf(stderr, "mysh: %s: %s\n", w, m);
}
int syserror(const char *w) {
    error(w, strerror(errno));
    return 1;
}
/* Видимый вывод спецсимволов; это оформление дампа, не повторный разбор. */
void print_quoted(const char *s) {
    putchar('"');
    for (; *s; s++) {
        switch (*s) {
        case '\n':
            fputs("\\n", stdout);
            break;
        case '\t':
            fputs("\\t", stdout);
            break;
        case '\r':
            fputs("\\r", stdout);
            break;
        case '\\':
            fputs("\\\\", stdout);
            break;
        case '"':
            fputs("\\\"", stdout);
            break;
        default:
            putchar((unsigned char)*s);
            break;
        }
    }
    putchar('"');
}
