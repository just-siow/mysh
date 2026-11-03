/* Неканонический редактор строки. Отдаёт текст, но не разбирает и не исполняет его. */
#ifndef EDITOR_H
#define EDITOR_H
#include "history.h"
enum { EDITOR_LINE = 1, EDITOR_EOF = 0, EDITOR_ERROR = -1, EDITOR_CANCEL = -2, EDITOR_SIGNAL = -3 };
int editor_readline(const char *prompt, const History *history, char **line, int *signal_number,
                    void (*tick)(void *), void *context);
#endif
