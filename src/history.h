/* История полных запросов текущего сеанса. Ничего не исполняет. */
#ifndef HISTORY_H
#define HISTORY_H
#include <stddef.h>
enum { HISTORY_LIMIT = 500 };
typedef struct {
    char **items;
    size_t count;
} History;
int history_add(History *history, const char *text);
const char *history_get(const History *history, size_t index);
void history_free(History *history);
#endif
