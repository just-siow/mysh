/* Поиск имён в директории для редактора. Не зависит от lexer/parser. */
#ifndef COMPLETION_H
#define COMPLETION_H
#include <stddef.h>
typedef struct {
    size_t start, end; /* Заменяемый диапазон исходной строки. */
    char *replacement; /* Безопасно цитированное слово, или NULL. */
    char **matches; /* Найденные имена, отсортированные для подсказки. */
    size_t count;
} Completion;
int completion_find(const char *line, size_t cursor, Completion *result);
void completion_free(Completion *result);
#endif
