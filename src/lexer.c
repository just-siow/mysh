/* Single pass scanner: quote removal, escapes and maximal operators. */
#include "lexer.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
static void add(Tokens *t, Kind k, char *s, size_t p, int plain) {
    t->v = resize(t->v, (t->n + 1) * sizeof(*t->v));
    t->v[t->n++] = (Token){.kind = k, .text = s, .pos = p, .plain = plain};
}
static void fail(Tokens *t, const char *s, int incomplete) {
    t->error = copy(s);
    t->incomplete = incomplete;
}
/* Bodies are read in declaration order after the command's newline.
   Shell operators inside a body are data, never command tokens. */
static void bodies(Tokens *t, const char *s, size_t *i) {
    for (size_t j = 0; j < t->n && !t->error; j++) {
        Token *w = &t->v[j];
        if (!w->heredoc || w->body)
            continue;
        size_t begin = *i;
        int found = 0;
        while (s[*i]) {
            size_t line = *i;
            while (s[*i] && s[*i] != '\n')
                (*i)++;
            size_t length = *i - line;
            if (length == strlen(w->text) && !memcmp(s + line, w->text, length)) {
                w->body = mem(line - begin + 1);
                memcpy(w->body, s + begin, line - begin);
                if (s[*i] == '\n')
                    (*i)++;
                found = 1;
                break;
            }
            if (s[*i] == '\n')
                (*i)++;
        }
        if (!found)
            fail(t, "unfinished here-document", 1);
    }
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
            } else if (c == '<' && s[i] == '<') {
                k = HEREDOC;
                i++;
                if (s[i] == '<') {
                    k = HERESTRING;
                    i++;
                }
            } else if ((c == '<' || c == '>') && s[i] == '&') {
                k = c == '<' ? DUP_IN : DUP_OUT;
                i++;
            }
            if ((c == '<' && (s[i] == '<' || s[i] == '>')) ||
                (c == '>' && (s[i] == '|' || s[i] == '&' || s[i] == '>')) ||
                (c == '&' && k == AMP && s[i] == '>')) {
                fail(&t, "unsupported redirection", 0);
                break;
            }
            char b[4] = {0};
            memcpy(b, s + start, i - start);
            add(&t, k, copy(b), start, 1);
            if (c == '\n')
                bodies(&t, s, &i);
            continue;
        }
        char *b = mem(strlen(s + i) + 1);
        char *status = mem(strlen(s + i) + 1);
        memset(status, '0', strlen(s + i));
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
                    if (q == '"' && s[i] == '\\' && s[i + 1] == '$' && s[i + 2] == '?') {
                        i++;
                        b[n++] = s[i++];
                        b[n++] = s[i++];
                        continue;
                    }
                    if (q == '"' && s[i] == '$' && s[i + 1] == '?')
                        status[n] = '1';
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
                    if (s[i] == '$' && s[i + 1] == '?') {
                        b[n++] = s[i++];
                        b[n++] = s[i++];
                        active = 1;
                        continue;
                    }
                    b[n++] = s[i++];
                    active = 1;
                }
            } else {
                if (c == '$' && s[i] == '?') {
                    status[n] = '1';
                    b[n++] = c;
                    b[n++] = s[i++];
                    active = 1;
                    digits = 0;
                    continue;
                }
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
        status[n] = 0;
        if (t.error || !active) {
            free(b);
            free(status);
        } else {
            Kind word_kind = digits && n && (s[i] == '<' || s[i] == '>') ? IO_NUMBER : WORD;
            int hd = t.n && t.v[t.n - 1].kind == HEREDOC;
            add(&t, word_kind, b, start, plain);
            t.v[t.n - 1].status = status;
            t.v[t.n - 1].heredoc = hd && word_kind == WORD;
        }
    }
    if (!t.error)
        for (size_t j = 0; j < t.n; j++)
            if (t.v[j].heredoc && !t.v[j].body) {
                fail(&t, "unfinished here-document", 1);
                break;
            }
    add(&t, END, copy(""), i, 1);
    return t;
}
void tokens_free(Tokens *t) {
    for (size_t i = 0; i < t->n; i++) {
        free(t->v[i].text);
        free(t->v[i].status);
        free(t->v[i].body);
    }
    free(t->v);
    free(t->error);
    *t = (Tokens){0};
}
void tokens_dump(const Tokens *t) {
    const char *names[] = {"WORD",      "PIPE",   "AMP",     "SEMI",    "AND",       "OR",
                           "LP",        "RP",     "IN",      "OUT",     "APP",       "END",
                           "IO_NUMBER", "DUP_IN", "DUP_OUT", "HEREDOC", "HERESTRING"};
    for (size_t i = 0; i < t->n; i++) {
        printf("%zu %s ", t->v[i].pos, names[t->v[i].kind]);
        print_quoted(t->v[i].text);
        if (t->v[i].status && strchr(t->v[i].status, '1')) {
            fputs(" STATUS_MASK=", stdout);
            print_quoted(t->v[i].status);
        }
        if (t->v[i].body) {
            fputs(" BODY=", stdout);
            print_quoted(t->v[i].body);
        }
        putchar('\n');
    }
}
