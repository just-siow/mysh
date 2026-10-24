/* Explicit command tree and recursive descent parser interface. */
#ifndef PARSER_H
#define PARSER_H
#include "lexer.h"
typedef struct Redirect {
    Kind kind;
    char *path;
    struct Redirect *next;
} Redirect;
typedef enum { SIMPLE, SUB, PIPELINE, BOTH, EITHER, SEQUENCE, BACKGROUND } NodeKind;
typedef struct Node {
    NodeKind kind;
    struct Node *left, *right;
    char **argv;
    size_t argc;
    Redirect *redir;
} Node;
Node *parse(const Tokens *t, char **error);
void node_free(Node *n);
void node_dump(const Node *n, int depth);
char *node_label(const Node *n);
#endif
