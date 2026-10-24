/* Single pass scanner: quote removal, escapes and maximal operators. */
#include "lexer.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
static void add(Tokens *t, Kind k, char *s, size_t p, int plain) {
    t->v = resize(t->v, (t->n + 1) * sizeof(*t->v));
    t->v[t->n++] = (Token){k, s, p, plain};
}
static void fail(Tokens *t, const char *s, int incomplete) {
    t->error = copy(s);
    t->incomplete = incomplete;
}
Tokens lex(const char *s) {
    Tokens t = {0};
    size_t i = 0;
    while (s[i] && !t.error) {
        if (s[i] == ' ' || s[i] == '\t') {
            i++;
            continue;
        }
        if (s[i] == '#') {
            while (s[i] && s[i] != '\n')
                i++;
            continue;
        }
        size_t start = i;
        char c = s[i];
        Kind k = END;
        if (c == '\n' || c == ';')
            k = SEMI;
        else if (c == '|')
            k = PIPE;
        else if (c == '&')
            k = AMP;
        else if (c == '(')
            k = LP;
        else if (c == ')')
            k = RP;
        else if (c == '<')
            k = IN;
        else if (c == '>')
            k = OUT;
        if (k != END) {
            i++;
            if (c == '|' && s[i] == '|') {
                k = OR;
                i++;
            } else if (c == '&' && s[i] == '&') {
                k = AND;
                i++;
            } else if (c == '>' && s[i] == '>') {
                k = APP;
                i++;
            }
            if ((c == '<' && (s[i] == '<' || s[i] == '>')) ||
                (c == '>' && (s[i] == '|' || s[i] == '&' || s[i] == '>')) ||
                (c == '&' && k == AMP && s[i] == '>')) {
                fail(&t, "unsupported redirection", 0);
                break;
            }
            char b[3] = {0};
            memcpy(b, s + start, i - start);
            add(&t, k, copy(b), start, 1);
            continue;
        }
        char *b = mem(strlen(s + i) + 1);
        size_t n = 0;
        int plain = 1, digits = 1, active = 0;
        while (s[i] && !strchr(" \t\n|&;()<>", s[i])) {
            c = s[i++];
            if (c == '#' && !active) {
                while (s[i] && s[i] != '\n')
                    i++;
                break;
            }
            if (c == '\'' || c == '"') {
                plain = 0;
                digits = 0;
                active = 1;
                char q = c;
                while (s[i] && s[i] != q) {
                    if (q == '"' && s[i] == '\\' &&
                        (s[i + 1] == '"' || s[i + 1] == '\\' || s[i + 1] == '\n')) {
                        i++;
                        if (s[i] == '\n') {
                            i++;
                            continue;
                        }
                    }
                    /* In this specification double quotes preserve every other byte. */
                    b[n++] = s[i++];
                }
                if (t.error)
                    break;
                if (!s[i]) {
                    fail(&t, "unclosed quote", 1);
                    break;
                }
                i++;
            } else if (c == '\\') {
                plain = 0;
                digits = 0;
                if (!s[i]) {
                    fail(&t, "unfinished escape", 1);
                    break;
                }
                if (s[i] == '\n') {
                    i++;
                    if (!s[i]) {
                        fail(&t, "line continuation", 1);
                        break;
                    }
                } else {
                    b[n++] = s[i++];
                    active = 1;
                }
            } else {
                if (strchr("$`*?[]{}", c) || (c == '~' && !active)) {
                    fail(&t, "unsupported expansion or grouping", 0);
                    break;
                }
                if (!isdigit((unsigned char)c))
                    digits = 0;
                b[n++] = c;
                active = 1;
            }
        }
        b[n] = 0;
        if (!t.error && digits && n && (s[i] == '<' || s[i] == '>'))
            fail(&t, "explicit file descriptors are unsupported", 0);
        if (t.error || !active)
            free(b);
        else
            add(&t, WORD, b, start, plain);
    }
    add(&t, END, copy(""), i, 1);
    return t;
}
void tokens_free(Tokens *t) {
    for (size_t i = 0; i < t->n; i++)
        free(t->v[i].text);
    free(t->v);
    free(t->error);
    *t = (Tokens){0};
}
void tokens_dump(const Tokens *t) {
    const char *names[] = {"WORD", "PIPE", "AMP", "SEMI", "AND", "OR",
                           "LP",   "RP",   "IN",  "OUT",  "APP", "END"};
    for (size_t i = 0; i < t->n; i++)
        printf("%zu %s [%s]\n", t->v[i].pos, names[t->v[i].kind], t->v[i].text);
}
