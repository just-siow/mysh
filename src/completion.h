#ifndef COMPLETION_H
#define COMPLETION_H
#include <stddef.h>
typedef struct {
	size_t start, end;
	char *replacement;
	char **matches;
	size_t count;
} Completion;
int completion_find(const char *line, size_t cursor, Completion *result);
void completion_free(Completion *result);
#endif
