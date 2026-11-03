/* Precedence: command > pipe > equal left-associative &&/|| > list. */
#include "parser.h"
#include "util.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
typedef struct {
    const Tokens *t;
    size_t i;
    char *err;
} Parser;
static Kind peek(Parser *p) {
    return p->t->v[p->i].kind;
}
static void bad(Parser *p, const char *m) {
    if (!p->err) {
        char prefix[64];
        snprintf(prefix, sizeof(prefix), "byte %zu: ", p->t->v[p->i].pos);
        p->err = mem(strlen(prefix) + strlen(m) + 1);
        strcpy(p->err, prefix);
        strcat(p->err, m);
    }
}
static Node *newnode(NodeKind k, Node *a, Node *b) {
    Node *n = mem(sizeof(*n));
    n->kind = k;
    n->left = a;
    n->right = b;
    return n;
}
static Node *list(Parser *p);
static int descriptor(const char *s, int *value) {
    if (!*s)
        return 0;
    int n = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || n > (INT_MAX - (*s - '0')) / 10)
            return 0;
        n = n * 10 + (*s - '0');
    }
    *value = n;
    return 1;
}
static int redirect(Parser *p, Node *n) {
    int fd = -1, explicit_fd = 0;
    if (peek(p) == IO_NUMBER) {
        explicit_fd = 1;
        if (!descriptor(p->t->v[p->i].text, &fd)) {
            bad(p, "invalid file descriptor");
            return 1;
        }
        p->i++;
    }
    Kind k = peek(p);
    if (k != IN && k != OUT && k != APP && k != DUP_IN && k != DUP_OUT && k != HEREDOC &&
        k != HERESTRING)
        return 0;
    p->i++;
    if (peek(p) != WORD) {
        bad(p, "expected redirection filename");
        return 1;
    }
    const Token *word = &p->t->v[p->i++];
    const char *s = word->text;
    int target;
    if ((k == DUP_IN || k == DUP_OUT) && strcmp(s, "-") && !descriptor(s, &target)) {
        bad(p, "expected descriptor number or '-' after duplication");
        return 1;
    }
    if ((k == IN || k == OUT || k == APP) &&
        (!strncmp(s, "/dev/tcp/", 9) || !strncmp(s, "/dev/udp/", 9)))
        bad(p, "network redirections are unsupported");
    Redirect **r = &n->redir;
    while (*r)
        r = &(*r)->next;
    *r = mem(sizeof(**r));
    (*r)->kind = k;
    (*r)->path = copy(s);
    (*r)->fd =
        explicit_fd ? fd : (k == IN || k == DUP_IN || k == HEREDOC || k == HERESTRING ? 0 : 1);
    (*r)->explicit_fd = explicit_fd;
    (*r)->status = copy(word->status ? word->status : "");
    if (k == HEREDOC) {
        if (!word->body)
            bad(p, "missing here-document body");
        else
            (*r)->body = copy(word->body);
        (*r)->expand_body = word->plain;
    }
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
            n->arg_status = resize(n->arg_status, (n->argc + 1) * sizeof(char *));
            n->arg_status[n->argc] = copy(t.status ? t.status : "");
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
    for (size_t i = 0; i < n->argc; i++) {
        free(n->argv[i]);
        free(n->arg_status[i]);
    }
    free(n->argv);
    free(n->arg_status);
    Redirect *r = n->redir;
    while (r) {
        Redirect *next = r->next;
        free(r->path);
        free(r->status);
        free(r->body);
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
    for (size_t i = 0; i < n->argc; i++) {
        fputs(" [", stdout);
        print_quoted(n->argv[i]);
        putchar(']');
        if (strchr(n->arg_status[i], '1')) {
            fputs(" STATUS_MASK=", stdout);
            print_quoted(n->arg_status[i]);
        }
    }
    puts("");
    for (Redirect *r = n->redir; r; r = r->next) {
        const char *op = r->kind == IN        ? "<"
                         : r->kind == OUT     ? ">"
                         : r->kind == APP     ? ">>"
                         : r->kind == DUP_IN  ? "<&"
                         : r->kind == DUP_OUT ? ">&"
                         : r->kind == HEREDOC ? "<<"
                                              : "<<<";
        printf("%*s", d + 2, "");
        if (r->explicit_fd)
            printf("%d", r->fd);
        printf("%s ", op);
        print_quoted(r->path);
        if (strchr(r->status, '1') && r->kind != HEREDOC) {
            fputs(" STATUS_MASK=", stdout);
            print_quoted(r->status);
        }
        if (r->kind == HEREDOC) {
            printf(" EXPAND_BODY=%d BODY=", r->expand_body);
            print_quoted(r->body ? r->body : "");
        }
        putchar('\n');
    }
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
        append(&s, " ");
        if (r->explicit_fd) {
            char number[32];
            snprintf(number, sizeof(number), "%d", r->fd);
            append(&s, number);
        }
        const char *op = r->kind == IN        ? "< "
                         : r->kind == OUT     ? "> "
                         : r->kind == APP     ? ">> "
                         : r->kind == DUP_IN  ? "<& "
                         : r->kind == DUP_OUT ? ">& "
                         : r->kind == HEREDOC ? "<< "
                                              : "<<< ";
        append(&s, op);
        append_word(&s, r->path);
    }
    return s;
}
