/* Expand at execution time, after the preceding command has set its status. */
#include "expand.h"
#include "util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char *expand_status(const char *text, const char *mask, int status) {
    char number[32];
    snprintf(number, sizeof(number), "%d", status);
    size_t length = strlen(text), digits = strlen(number), used = 0;
    char *out = mem(length * (digits + 1) + 1);
    for (size_t i = 0; i < length; i++) {
        if (mask && mask[i] == '1' && text[i] == '$' && text[i + 1] == '?') {
            memcpy(out + used, number, digits);
            used += digits;
            i++;
        } else
            out[used++] = text[i];
    }
    return out;
}
char *expand_body(const char *text, int status) {
    size_t length = strlen(text), used = 0;
    char *plain = mem(length + 1), *mask = mem(length + 1);
    memset(mask, '0', length);
    for (size_t i = 0; i < length; i++) {
        if (text[i] == '\\' && strchr("\\$`\n", text[i + 1]) && text[i + 1]) {
            i++;
            if (text[i] != '\n')
                plain[used++] = text[i];
        } else {
            if (text[i] == '$' && text[i + 1] == '?')
                mask[used] = '1';
            plain[used++] = text[i];
        }
    }
    char *out = expand_status(plain, mask, status);
    free(plain);
    free(mask);
    return out;
}
