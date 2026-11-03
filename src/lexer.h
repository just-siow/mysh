/* Token stream, independent of parsing and execution. */
#ifndef LEXER_H
#define LEXER_H
#include <stddef.h>
typedef enum {
    WORD,
    PIPE,
    AMP,
    SEMI,
    AND,
    OR,
    LP,
    RP,
    IN,
    OUT,
    APP,
    END,
    IO_NUMBER,
    DUP_IN,
    DUP_OUT,
    HEREDOC,
    HERESTRING
} Kind;
typedef struct {
    Kind kind;
    char *text;
    size_t pos;
    int plain;
    char *status; /* '1' at each expandable $? byte offset; otherwise '0'. */
    char *body;   /* Raw here-doc body, owned by delimiter token. */
    int heredoc;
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
