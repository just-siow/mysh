/* Общие функции C-тестов: запуск процесса, сбор вывода и проверки. */
#ifndef TEST_COMMON_H
#define TEST_COMMON_H
#include <sys/types.h>
typedef struct {
    char *out, *err;
    int status;
} Result;
void require(int condition, const char *message);
void sleep_ms(long milliseconds);
void write_all(int fd, const char *text);
int wait_timeout(pid_t pid, int seconds);
Result run_program(char *const argv[], const char *input, const char *cwd, int seconds);
void result_free(Result *r);
char *read_file(const char *path);
char *shell_path(void);
#endif
