/* Precedence: command > pipe > equal left-associative &&/|| > list. */
#include "parser.h"
#include "util.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
typedef struct {
    const Tokens *t;
    size_t i;
    char *err;
} Parser;
static Kind peek(Parser *p) {
    return p->t->v[p->i].kind;
}
static void bad(Parser *p, const char *m) {
    if (!p->err)
        p->err = copy(m);
}
static Node *newnode(NodeKind k, Node *a, Node *b) {
    Node *n = mem(sizeof(*n));
    n->kind = k;
    n->left = a;
    n->right = b;
    return n;
}
static Node *list(Parser *p);
static int redirect(Parser *p, Node *n) {
    Kind k = peek(p);
    if (k != IN && k != OUT && k != APP)
        return 0;
    p->i++;
    if (peek(p) != WORD) {
        bad(p, "expected redirection filename");
        return 1;
    }
    const char *s = p->t->v[p->i++].text;
    if (!strncmp(s, "/dev/tcp/", 9) || !strncmp(s, "/dev/udp/", 9))
        bad(p, "network redirections are unsupported");
    Redirect **r = &n->redir;
    while (*r)
        r = &(*r)->next;
    *r = mem(sizeof(**r));
    (*r)->kind = k;
    (*r)->path = copy(s);
    return 1;
}
static int reserved(const char *s) {
    const char *words[] = {"if",    "then",     "else", "elif",   "fi",  "while",
                           "until", "do",       "done", "for",    "in",  "case",
                           "esac",  "function", "!",    "export", "set", "unset",
                           "alias", "unalias",  "trap", NULL};
    for (int i = 0; words[i]; i++)
        if (!strcmp(s, words[i]))
            return 1;
    const char *eq = strchr(s, '=');
    if (eq && eq > s) {
        int valid = isalpha((unsigned char)*s) || *s == '_';
        for (const char *q = s + 1; q < eq; q++)
            valid = valid && (isalnum((unsigned char)*q) || *q == '_');
        if (valid)
            return 1;
    }
    return 0;
}
static Node *command(Parser *p) {
    Node *n;
    if (peek(p) == LP) {
        p->i++;
        n = newnode(SUB, list(p), NULL);
        if (peek(p) != RP)
            bad(p, "expected closing parenthesis");
        else
            p->i++;
        while (!p->err && redirect(p, n)) {
        }
    } else {
        n = newnode(SIMPLE, NULL, NULL);
        while (!p->err) {
            if (redirect(p, n))
                continue;
            if (peek(p) != WORD)
                break;
            Token t = p->t->v[p->i++];
            if (!n->argc && t.plain && reserved(t.text))
                bad(p, "unsupported shell construction");
            n->argv = resize(n->argv, (n->argc + 2) * sizeof(char *));
            n->argv[n->argc++] = copy(t.text);
            n->argv[n->argc] = NULL;
        }
        if (!n->argc)
            bad(p, "expected command");
    }
    return n;
}
static Node *pipeline(Parser *p) {
    Node *n = command(p);
    while (!p->err && peek(p) == PIPE) {
        p->i++;
        n = newnode(PIPELINE, n, command(p));
    }
    return n;
}
static Node *andor(Parser *p) {
    Node *n = pipeline(p);
    while (!p->err && (peek(p) == AND || peek(p) == OR)) {
        Kind k = peek(p);
        p->i++;
        n = newnode(k == AND ? BOTH : EITHER, n, pipeline(p));
    }
    return n;
}
static Node *list(Parser *p) {
    Node *result = NULL;
    while (peek(p) == SEMI && !strcmp(p->t->v[p->i].text, "\n"))
        p->i++;
    Node *item = andor(p);
    while (!p->err && (peek(p) == SEMI || peek(p) == AMP)) {
        Kind k = peek(p);
        p->i++;
        if (k == AMP)
            item = newnode(BACKGROUND, item, NULL);
        result = result ? newnode(SEQUENCE, result, item) : item;
        item = NULL;
        while (peek(p) == SEMI && !strcmp(p->t->v[p->i].text, "\n"))
            p->i++;
        if (peek(p) == END || peek(p) == RP)
            break;
        item = andor(p);
    }
    return item ? (result ? newnode(SEQUENCE, result, item) : item) : result;
}
Node *parse(const Tokens *t, char **err) {
    Parser p = {t, 0, NULL};
    Node *n = NULL;
    while (peek(&p) == SEMI && !strcmp(t->v[p.i].text, "\n"))
        p.i++;
    if (peek(&p) != END)
        n = list(&p);
    if (!p.err && peek(&p) != END)
        bad(&p, "unexpected token");
    *err = p.err;
    if (p.err) {
        node_free(n);
        return NULL;
    }
    return n;
}
void node_free(Node *n) {
    if (!n)
        return;
    node_free(n->left);
    node_free(n->right);
    for (size_t i = 0; i < n->argc; i++)
        free(n->argv[i]);
    free(n->argv);
    Redirect *r = n->redir;
    while (r) {
        Redirect *next = r->next;
        free(r->path);
        free(r);
        r = next;
    }
    free(n);
}
void node_dump(const Node *n, int d) {
    if (!n)
        return;
    const char *names[] = {"SIMPLE", "SUBSHELL", "PIPE", "AND", "OR", "LIST", "BACKGROUND"};
    printf("%*s%s", d, "", names[n->kind]);
    for (size_t i = 0; i < n->argc; i++)
        printf(" [%s]", n->argv[i]);
    puts("");
    for (Redirect *r = n->redir; r; r = r->next)
        printf("%*s%s [%s]\n", d + 2, "",
               r->kind == IN    ? "<"
               : r->kind == OUT ? ">"
                                : ">>",
               r->path);
    node_dump(n->left, d + 2);
    node_dump(n->right, d + 2);
}
static void append(char **s, const char *v) {
    size_t a = strlen(*s), b = strlen(v);
    *s = resize(*s, a + b + 1);
    memcpy(*s + a, v, b + 1);
}
static void append_word(char **s, const char *word) {
    if (*word && !strpbrk(word, " \t\n|&;()<>'\"\\$`*?[]{}~#")) {
        append(s, word);
        return;
    }
    append(s, "'");
    for (const char *p = word; *p; p++) {
        if (*p == '\'')
            append(s, "'\\''");
        else {
            char byte[2] = {*p, 0};
            append(s, byte);
        }
    }
    append(s, "'");
}
char *node_label(const Node *n) {
    char *s = copy("");
    if (!n)
        return s;
    if (n->kind == SIMPLE) {
        for (size_t i = 0; i < n->argc; i++) {
            if (i)
                append(&s, " ");
            append_word(&s, n->argv[i]);
        }
    } else {
        char *a = node_label(n->left);
        if (n->kind == SUB)
            append(&s, "(");
        append(&s, a);
        free(a);
        if (n->kind == SUB)
            append(&s, ")");
        else if (n->kind == BACKGROUND)
            append(&s, " &");
        else {
            const char *op = n->kind == PIPELINE ? " | "
                             : n->kind == BOTH   ? " && "
                             : n->kind == EITHER ? " || "
                                                 : "; ";
            append(&s, op);
            char *b = node_label(n->right);
            append(&s, b);
            free(b);
        }
    }
    for (Redirect *r = n->redir; r; r = r->next) {
        append(&s, r->kind == IN ? " < " : r->kind == OUT ? " > " : " >> ");
        append_word(&s, r->path);
    }
    return s;
}
