/* Tab дополняет файлы/каталоги, включая пробелы, кавычки и незакрытые кавычки ввода. */
#include "completion.h"
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int separator(char c) {
    return c && strchr(" \t\n|&;()<>", c) != NULL;
}

/* Это поиск редактируемого слова, а не синтаксический анализ команды.
   В отличие от лексера он обязан принимать ещё НЕ закрытую кавычку. */
static size_t word_start(const char *s, size_t cursor, int *comment) {
    size_t start = 0;
    char quote = 0;
    *comment = 0;
    for (size_t i = 0; i < cursor; i++) {
        char c = s[i];
        if (*comment) {
            if (c == '\n') {
                *comment = 0;
                start = i + 1;
            }
            continue;
        }
        if (quote) {
            if (c == quote)
                quote = 0;
            else if (quote == '"' && c == '\\' && i + 1 < cursor && strchr("\"\\\n", s[i + 1]))
                i++;
        } else if (c == '\\' && i + 1 < cursor)
            i++;
        else if (c == '\'' || c == '"')
            quote = c;
        else if (c == '#' && i == start)
            *comment = 1;
        else if (separator(c))
            start = i + 1;
    }
    return start;
}
static size_t word_end(const char *s, size_t start) {
    char quote = 0;
    size_t i = start;
    for (; s[i]; i++) {
        char c = s[i];
        if (quote) {
            if (c == quote)
                quote = 0;
            else if (quote == '"' && c == '\\' && s[i + 1] && strchr("\"\\\n", s[i + 1]))
                i++;
        } else if (c == '\\' && s[i + 1])
            i++;
        else if (c == '\'' || c == '"')
            quote = c;
        else if (separator(c))
            break;
    }
    return i;
}
static char *decode(const char *s, size_t start, size_t end) {
    char *word = malloc(end - start + 1);
    if (!word)
        return NULL;
    size_t n = 0;
    char quote = 0;
    for (size_t i = start; i < end; i++) {
        char c = s[i];
        if (quote) {
            if (c == quote) {
                quote = 0;
                continue;
            }
            if (quote == '"' && c == '\\' && i + 1 < end && strchr("\"\\\n", s[i + 1])) {
                c = s[++i];
                if (c == '\n')
                    continue;
            }
        } else if (c == '\'' || c == '"') {
            quote = c;
            continue;
        } else if (c == '\\' && i + 1 < end) {
            c = s[++i];
            if (c == '\n')
                continue;
        }
        word[n++] = c;
    }
    word[n] = 0;
    return word;
}
static char *encode(const char *word, size_t length, int space) {
    int quote = !*word;
    for (const unsigned char *p = (const unsigned char *)word; *p; p++)
        if (*p < 32 || *p == 127 || strchr(" \t\n|&;()<>'\"\\$`*?[]{}~#=", *p))
            quote = 1;
    size_t n = 0;
    char *out = malloc(length * 4 + 4);
    if (!out)
        return NULL;
    if (quote)
        out[n++] = '\'';
    for (size_t i = 0; i < length; i++) {
        if (quote && word[i] == '\'') {
            memcpy(out + n, "'\\''", 4);
            n += 4;
        } else
            out[n++] = word[i];
    }
    if (quote)
        out[n++] = '\'';
    if (space)
        out[n++] = ' ';
    out[n] = 0;
    return out;
}
static int compare(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}
void completion_free(Completion *r) {
    for (size_t i = 0; i < r->count; i++)
        free(r->matches[i]);
    free(r->matches);
    free(r->replacement);
    *r = (Completion){0};
}
int completion_find(const char *line, size_t cursor, Completion *r) {
    *r = (Completion){0};
    if (cursor > strlen(line)) {
        errno = EINVAL;
        return -1;
    }
    int comment;
    r->start = word_start(line, cursor, &comment);
    if (comment)
        return 0;
    r->end = word_end(line, r->start);
    char *prefix = decode(line, r->start, cursor);
    if (!prefix)
        return -1;
    char *slash = strrchr(prefix, '/');
    size_t path_length = slash ? (size_t)(slash - prefix + 1) : 0;
    const char *base = prefix + path_length;
    char *directory = malloc(path_length + 2);
    if (!directory) {
        free(prefix);
        return -1;
    }
    if (path_length) {
        memcpy(directory, prefix, path_length);
        directory[path_length] = 0;
    } else
        strcpy(directory, ".");
    DIR *dir = opendir(directory);
    free(directory);
    if (!dir) {
        int e = errno;
        free(prefix);
        errno = e;
        return -1;
    }
    int saved_error = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            saved_error = errno;
            break;
        }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        if (name[0] == '.' && base[0] != '.')
            continue;
        if (strncmp(name, base, strlen(base)))
            continue;
        struct stat info;
        int isdir = 0;
        if (fstatat(dirfd(dir), name, &info, 0) == 0)
            isdir = S_ISDIR(info.st_mode);
        /* Broken/inaccessible symlinks can still be completed as file names. */
        char *match = malloc(strlen(name) + 2);
        if (!match) {
            saved_error = ENOMEM;
            break;
        }
        strcpy(match, name);
        if (isdir)
            strcat(match, "/");
        char **matches = realloc(r->matches, (r->count + 1) * sizeof(*matches));
        if (!matches) {
            free(match);
            saved_error = ENOMEM;
            break;
        }
        r->matches = matches;
        r->matches[r->count++] = match;
    }
    if (closedir(dir) < 0 && !saved_error)
        saved_error = errno;
    if (!saved_error && r->count) {
        qsort(r->matches, r->count, sizeof(*r->matches), compare);
        size_t common = strlen(r->matches[0]);
        for (size_t i = 1; i < r->count; i++) {
            size_t j = 0;
            while (j < common && r->matches[0][j] == r->matches[i][j])
                j++;
            common = j;
        }
        /* Не вставляем половину многобайтового UTF-8 символа общего префикса. */
        while (common && ((unsigned char)r->matches[0][common] & 0xc0) == 0x80)
            common--;
        if (r->count == 1 || common > strlen(base)) {
            char *word = malloc(path_length + common + 1);
            if (!word)
                saved_error = ENOMEM;
            else {
                memcpy(word, prefix, path_length);
                memcpy(word + path_length, r->matches[0], common);
                word[path_length + common] = 0;
                int space = r->count == 1 && path_length + common > 0 &&
                            word[path_length + common - 1] != '/' && line[r->end] != ' ' &&
                            line[r->end] != '\t';
                r->replacement = encode(word, path_length + common, space);
                free(word);
                if (!r->replacement)
                    saved_error = ENOMEM;
            }
        }
    }
    free(prefix);
    if (saved_error) {
        completion_free(r);
        errno = saved_error;
        return -1;
    }
    return 0;
}
