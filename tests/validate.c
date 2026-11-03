/* Полная проверка на C. Каждый инструмент запускается через fork/execvp. */
#include "test_common.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static Result step(FILE *log, char *const args[], int expected, int timeout) {
    fputs("\n$", log);
    fputs("RUN", stdout);
    for (size_t i = 0; args[i]; i++) {
        fprintf(log, " %s", args[i]);
        printf(" %s", args[i]);
    }
    fputc('\n', log);
    putchar('\n');
    require(fflush(log) == 0 && fflush(stdout) == 0, "flush log");
    Result r = run_program(args, NULL, NULL, timeout);
    fprintf(log, "%s%sEXIT: %d\n", r.out, r.err, r.status);
    require(fflush(log) == 0, "flush log");
    if (r.status != expected)
        fprintf(stderr, "%s%s", r.out, r.err);
    require(r.status == expected, "validation step failed (see validation-results.txt)");
    return r;
}
static void simple(FILE *log, char *const args[]) {
    Result r = step(log, args, 0, 120);
    result_free(&r);
}
static void build(FILE *log, const char *compiler) {
    char option[256];
    snprintf(option, sizeof(option), "CC=%s", compiler);
    char *version[] = {(char *)compiler, "--version", NULL};
    simple(log, version);
    char *clean[] = {"make", "clean", NULL};
    simple(log, clean);
    char *make[] = {"make", option, "all", "tests/bin/test-shell", "tests/bin/test-pty", NULL};
    Result r = step(log, make, 0, 120);
    require(!strstr(r.out, "warning:") && !strstr(r.err, "warning:"), "compiler warning");
    result_free(&r);
    char *test[] = {"make", "test", "test-pty", NULL};
    simple(log, test);
}
static void valgrind(FILE *log, const char *command, int expected) {
    char *args[] = {"valgrind",
                    "--leak-check=full",
                    "--track-fds=yes",
                    "--errors-for-leak-kinds=definite,indirect,possible",
                    "--error-exitcode=99",
                    "./mysh",
                    "-c",
                    (char *)command,
                    NULL};
    Result r = step(log, args, expected, 120);
    const char *p = r.err;
    int summaries = 0;
    while ((p = strstr(p, "ERROR SUMMARY:"))) {
        unsigned errors = 1;
        require(sscanf(p, "ERROR SUMMARY: %u", &errors) == 1 && !errors, "Valgrind errors");
        summaries++;
        p++;
    }
    require(summaries > 0, "missing Valgrind summary");
    const char *kinds[] = {"definitely lost:", "indirectly lost:", "possibly lost:"};
    for (size_t i = 0; i < 3; i++) {
        p = r.err;
        while ((p = strstr(p, kinds[i]))) {
            p += strlen(kinds[i]);
            unsigned long lost = 1;
            require(sscanf(p, "%lu", &lost) == 1 && lost == 0, "lost memory");
        }
    }
    p = r.err;
    while ((p = strstr(p, "FILE DESCRIPTORS:"))) {
        unsigned total, standard;
        require(sscanf(p, "FILE DESCRIPTORS: %u open (%u std)", &total, &standard) == 2 &&
                    total == standard,
                "descriptor leak");
        p++;
    }
    result_free(&r);
}
int main(int argc, char **argv) {
    const char *clang = argc == 2 ? argv[1] : "clang";
    require(argc <= 2, "usage: validate [clang-name]");
    FILE *log = fopen("validation-results.txt", "w");
    require(log != NULL, "open validation log");
    require(fcntl(fileno(log), F_SETFD, FD_CLOEXEC) == 0, "close log on exec");
    time_t now = time(NULL);
    require(now != (time_t)-1, "time");
    fprintf(log, "mysh validation, C-only test suite; Unix time: %lld\n", (long long)now);
    build(log, "gcc");
    build(log, clang);
    char *analyze[] = {(char *)clang,
                       "--analyze",
                       "-D_POSIX_C_SOURCE=200809L",
                       "-std=c23",
                       "-Wall",
                       "-Wextra",
                       "-Xanalyzer",
                       "-analyzer-output=text",
                       "src/builtins.c",
                       "src/exec.c",
                       "src/expand.c",
                       "src/editor.c",
                       "src/history.c",
                       "src/completion.c",
                       "src/jobs.c",
                       "src/lexer.c",
                       "src/main.c",
                       "src/parser.c",
                       "src/redir.c",
                       "src/signals.c",
                       "src/util.c",
                       NULL};
    Result r = step(log, analyze, 0, 120);
    require(!strstr(r.err, "warning:"), "static analyzer warning");
    result_free(&r);
    char *debug[] = {"make", "debug", "CC=gcc", NULL};
    simple(log, debug);
    char *test[] = {"make", "test", "test-pty", NULL};
    simple(log, test);
    char *clean[] = {"make", "clean", NULL};
    simple(log, clean);
    char *normal[] = {"make", "CC=gcc", "all", "tests/bin/test-pty", NULL};
    simple(log, normal);
    char *repeat[] = {"tests/bin/test-pty", "20", NULL};
    simple(log, repeat);
    valgrind(log, "echo hi | cat; (cd /; pwd); sleep 0.01 & wait", 0);
    char dir[] = "/tmp/mysh-valgrind-XXXXXX";
    require(mkdtemp(dir) != NULL, "mkdtemp");
    char command[2048], file[512];
    snprintf(file, sizeof(file), "%s/out", dir);
    snprintf(command, sizeof(command), "echo hi > %s; cat < %s | cat; echo restored", file, file);
    valgrind(log, command, 0);
    require(unlink(file) == 0 && rmdir(dir) == 0, "remove temporary output");
    valgrind(log, "echo before; echo x |", 2);
    valgrind(log, "echo hello > /definitely-missing-mysh/out", 1);
    valgrind(log, "nonexistent_mysh_command", 127);
    valgrind(log, "sh -c 'exit 7' & wait %1", 7);
    valgrind(log, "false; echo $?; cat <<< \"$?\"; cat <<E\n$?\nE\n", 0);
    valgrind(log, "echo x 2>&1; echo y 3>&1 1>&3; echo restored", 0);
    valgrind(log, "echo x 2>&bad", 2);
    fputs("\nPASS: C-only tests; GCC, Clang C23, 13 functional groups, 10 PTY groups, 20 PTY "
          "repeats, static analysis, ASan/UBSan, Valgrind.\n",
          log);
    require(fclose(log) == 0, "close validation log");
    puts("PASS. Evidence: validation-results.txt");
    return 0;
}
