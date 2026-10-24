/* Token stream, independent of parsing and execution. */
#ifndef LEXER_H
#define LEXER_H
#include <stddef.h>
typedef enum { WORD, PIPE, AMP, SEMI, AND, OR, LP, RP, IN, OUT, APP, END } Kind;
typedef struct {
    Kind kind;
    char *text;
    size_t pos;
    int plain;
} Token;
typedef struct {
    Token *v;
    size_t n;
    char *error;
    int incomplete;
} Tokens;
Tokens lex(const char *s);
void tokens_free(Tokens *t);
void tokens_dump(const Tokens *t);
#endif
