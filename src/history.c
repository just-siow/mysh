/* Храним последние 500 запросов; пустые и последовательные дубликаты пропускаем. */
#include "history.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

int history_add(History *h, const char *text) {
    size_t length = strlen(text);
    if (length && text[length - 1] == '\n')
        length--;
    size_t i = 0;
    while (i < length && isspace((unsigned char)text[i]))
        i++;
    if (i == length)
        return 0;
    if (h->count && strlen(h->items[h->count - 1]) == length &&
        !memcmp(h->items[h->count - 1], text, length))
        return 0;
    char *item = malloc(length + 1);
    if (!item)
        return -1;
    memcpy(item, text, length);
    item[length] = 0;
    if (h->count < HISTORY_LIMIT) {
        char **items = realloc(h->items, (h->count + 1) * sizeof(*items));
        if (!items) {
            free(item);
            return -1;
        }
        h->items = items;
    } else {
        free(h->items[0]);
        memmove(h->items, h->items + 1, (h->count - 1) * sizeof(*h->items));
        h->count--;
    }
    h->items[h->count++] = item;
    return 0;
}
const char *history_get(const History *h, size_t index) {
    return h && index < h->count ? h->items[index] : NULL;
}
void history_free(History *h) {
    for (size_t i = 0; i < h->count; i++)
        free(h->items[i]);
    free(h->items);
    *h = (History){0};
}
