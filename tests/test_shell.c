/* Функциональные тесты: эталон bash, ошибки, файлы, фон и стабильность FD. */
#include "test_common.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

static Result shell(const char *path, const char *command, const char *input, const char *cwd) {
    char *args[] = {(char *)path, "-c", (char *)command, NULL};
    if (!command)
        args[1] = NULL;
    return run_program(args, input, cwd, 15);
}
static void check(Result r, int status, const char *out) {
    if (r.status != status || (out && strcmp(r.out, out))) {
        fprintf(stderr, "Expected status=%d output=[%s]; got status=%d output=[%s] stderr=[%s]\n",
                status, out ? out : "any", r.status, r.out, r.err);
        require(0, "unexpected shell result");
    }
    require(!strstr(r.err, "AddressSanitizer") && !strstr(r.err, "runtime error:"),
            "sanitizer diagnostic");
    result_free(&r);
}
static void equivalent(const char *path) {
    const char *commands[] = {"echo hello",
                              "echo -n one two",
                              "printf '<%s>\\n' '' a\"b c\"d",
                              "echo a\\ b x\\|y",
                              "echo \"a\\tb\" 'a\\tb' '' ''",
                              "echo abc#def # comment",
                              "echo hi; # comment",
                              "false && echo no || echo yes",
                              "true || echo no && echo yes",
                              "false || true && echo yes",
                              "true && false || echo yes",
                              "printf abc | tr a-z A-Z | cat | wc -c",
                              "yes | head -n 2",
                              "false | true",
                              "true | false",
                              "(echo one; (echo two)) | cat",
                              "pwd; (cd /; pwd); pwd",
                              "pwd; cd / | cat; pwd",
                              "echo before; sleep 0.01 & echo after; wait",
                              "false && echo no & wait",
                              "sleep 0.01 & wait %1",
                              "false; exit",
                              "exit 257",
                              "exit -1",
                              "echo hi\n\necho bye\n",
                              "# comment\necho yes",
                              NULL};
    for (size_t i = 0; commands[i]; i++) {
        char *args[] = {"bash", "--noprofile", "--norc", "-c", (char *)commands[i], NULL};
        Result reference = run_program(args, NULL, NULL, 15);
        Result actual = shell(path, commands[i], NULL, NULL);
        if (actual.status != reference.status || strcmp(actual.out, reference.out))
            fprintf(stderr, "Command: %s\n", commands[i]);
        check(actual, reference.status, reference.out);
        result_free(&reference);
    }
    puts("PASS: 26 comparisons with bash");
}
static void invalid(const char *path) {
    const char *commands[] = {"echo before; echo $HOME",
                              "echo before; echo *",
                              "echo before; echo ~",
                              "echo before; echo hi 2>&bad",
                              "echo before; cat << EOF",
                              "echo before; echo x &> out",
                              "echo before; echo x >| out",
                              "echo before; A=b",
                              "echo before; if true; then echo x; fi",
                              "echo before; { echo x; }",
                              "echo before; echo $(pwd)",
                              "echo before; echo `pwd`",
                              "echo before; echo x |",
                              "echo before; (echo x",
                              "echo before; > out",
                              "echo before; echo x &&",
                              "echo before; echo x ;; echo y",
                              "echo before; echo \"unterminated",
                              "echo before; ()",
                              "echo before; echo hi > /dev/tcp/localhost/80",
                              NULL};
    for (size_t i = 0; commands[i]; i++) {
        Result r = shell(path, commands[i], NULL, NULL);
        require(strstr(r.err, "mysh:") != NULL, "missing syntax diagnostic");
        check(r, 2, "");
    }
    puts("PASS: 20 invalid lines rejected atomically");
}
static void files(const char *path, const char *dir) {
    check(shell(path, "> first echo hi > second; echo tail >> second; cat < second; echo visible",
                NULL, dir),
          0, "hi\ntail\nvisible\n");
    char name[512];
    snprintf(name, sizeof(name), "%s/first", dir);
    char *s = read_file(name);
    require(!*s, "left-to-right truncation");
    free(s);
    snprintf(name, sizeof(name), "%s/second", dir);
    s = read_file(name);
    require(!strcmp(s, "hi\ntail\n"), "append content");
    free(s);
    check(shell(path, "(echo a; echo b) > sub; cat < sub | cat", NULL, dir), 0, "a\nb\n");
    Result r = shell(path, "echo no > missing/out; echo restored", NULL, dir);
    require(strstr(r.err, "mysh:") != NULL, "redirection diagnostic");
    check(r, 0, "restored\n");
    check(shell(path, "cat < nonexistent", NULL, dir), 1, "");
    puts("PASS: ordered redirections, append, subshell and restore");
}
static void statuses(const char *path, const char *dir) {
    check(shell(path, "nonexistent_mysh_command", NULL, NULL), 127, "");
    check(shell(path, "/", NULL, NULL), 126, "");
    check(shell(path, "sh -c 'kill -TERM $$'", NULL, NULL), 143, "");
    char name[512];
    snprintf(name, sizeof(name), "%s/program", dir);
    FILE *f = fopen(name, "w");
    require(f != NULL, "create executable");
    require(fputs("echo should-not-run\n", f) >= 0 && fclose(f) == 0, "write executable");
    require(chmod(name, 0755) == 0, "chmod");
    check(shell(path, name, NULL, NULL), 126, "");
    require(chmod(name, 0644) == 0, "chmod");
    check(shell(path, name, NULL, NULL), 126, "");
    puts("PASS: statuses 126, 127, 128+signal and invalid executable");
}
static void input_modes(const char *path) {
    const char *inputs[] = {"echo first\necho \"bad\necho forbidden\n",
                            "sh -c 'exit 2'\necho continues\n",
                            "echo hello\\\nworld\n",
                            "cat\nremaining data\n",
                            "cat &\nwait\necho retained\n",
                            "printf '<%s>\\n' \\\n x\n"};
    const char *outputs[] = {"first\n",          "continues\n", "helloworld\n",
                             "remaining data\n", "retained\n",  "<x>\n"};
    for (size_t i = 0; i < sizeof(inputs) / sizeof(*inputs); i++)
        check(shell(path, NULL, inputs[i], NULL), i ? 0 : 2, outputs[i]);
    puts("PASS: stdin mode, continuation and child input ownership");
}
static int count_fds(pid_t pid) {
    char name[128];
    snprintf(name, sizeof(name), "/proc/%ld/fd", (long)pid);
    DIR *dir = opendir(name);
    require(dir != NULL, "open /proc fd");
    int count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)))
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
            count++;
    require(closedir(dir) == 0, "closedir");
    return count;
}
static void line_is(FILE *f, const char *expected) {
    char buffer[256];
    require(fgets(buffer, sizeof(buffer), f) != NULL, "read marker");
    require(!strcmp(buffer, expected), "wrong marker");
}
static void descriptors(const char *path, const char *dir) {
    int input[2], output[2];
    require(pipe(input) == 0 && pipe(output) == 0, "pipe");
    pid_t pid = fork();
    require(pid >= 0, "fork");
    if (!pid) {
        int nullfd = open("/dev/null", O_WRONLY);
        if (setpgid(0, 0) < 0 || chdir(dir) < 0 || nullfd < 0 || dup2(input[0], 0) < 0 ||
            dup2(output[1], 1) < 0 || dup2(nullfd, 2) < 0)
            _exit(125);
        close(input[0]);
        close(input[1]);
        close(output[0]);
        close(output[1]);
        close(nullfd);
        execl(path, path, (char *)NULL);
        _exit(127);
    }
    close(input[0]);
    close(output[1]);
    FILE *reader = fdopen(output[0], "r");
    require(reader != NULL, "fdopen");
    write_all(input[1], "echo READY\n");
    line_is(reader, "READY\n");
    int before = count_fds(pid);
    for (int i = 0; i < 120; i++)
        write_all(input[1], "echo data > out; cat < out | cat > out2; sleep 0.001 & wait\n");
    write_all(input[1], "echo FINISHED\n");
    line_is(reader, "FINISHED\n");
    require(before == count_fds(pid), "file descriptor count increased");
    write_all(input[1], "exit\n");
    require(close(input[1]) == 0 && fclose(reader) == 0, "close test pipes");
    require(wait_timeout(pid, 15) == 0, "descriptor test exit");
    puts("PASS: 120 repetitions without FD growth");
}
static void background(const char *path) {
    check(shell(path, "sh -c 'exit 7' & wait %1", NULL, NULL), 7, "");
    check(shell(path, "sleep 5 & kill -TERM %1; wait %1", NULL, NULL), 143, "");
    Result r = shell(path, "sleep 0.01 & wait; sleep 0.01 & wait", NULL, NULL);
    char *first = strstr(r.err, "[1]");
    require(first && strstr(first + 3, "[1]"), "job ID reuse");
    check(r, 0, "");
    check(shell(path, "fg", NULL, NULL), 1, "");
    check(shell(path, "bg", NULL, NULL), 1, "");
    puts("PASS: background wait, kill and job ID reuse");
}
static void builtins(const char *path) {
    char *nohome[] = {"env", "-u", "HOME", (char *)path, "-c", "cd", NULL};
    check(run_program(nohome, NULL, NULL, 15), 1, "");
    char *env[] = {"env", "MYSH_TEST=inherited", (char *)path, "-c", "printenv MYSH_TEST", NULL};
    check(run_program(env, NULL, NULL, 15), 0, "inherited\n");
    check(shell(path, "cd / /tmp", NULL, NULL), 2, "");
    check(shell(path, "pwd -x", NULL, NULL), 2, "");
    Result r = shell(path, "help", NULL, NULL);
    require(strstr(r.out, "wait") != NULL, "help content");
    check(r, 0, NULL);
    puts("PASS: builtins and inherited environment");
}
static void dumps(const char *path) {
    char *tokens[] = {(char *)path, "--dump-tokens", "-c", "echo a\"b c\" | cat", NULL};
    Result r = run_program(tokens, NULL, NULL, 15);
    require(strstr(r.out, "WORD \"ab c\"") != NULL, "token dump");
    check(r, 0, NULL);
    char *ast[] = {(char *)path, "--dump-ast", "-c", "echo x && (echo y | cat)", NULL};
    r = run_program(ast, NULL, NULL, 15);
    require(strstr(r.out, "AND") && strstr(r.out, "SUBSHELL") && strstr(r.out, "PIPE") &&
                strstr(r.out, "SIMPLE"),
            "AST dump");
    check(r, 0, NULL);
    puts("PASS: token and AST dumps");
}
static void extended(const char *path, const char *dir) {
    const char *cases[] = {"echo hello | tr a-z A-Z",
                           "false || echo \"сработало ||\"",
                           "false; echo $?; true; echo $?",
                           "nosuchcmd; echo $?",
                           "false; echo \"$?\" '$?' \\$? x$?y",
                           "false; (echo $?; true; echo $?); echo $?",
                           "false; echo $? | cat",
                           "cat <<< \"строка из here-string\"",
                           "false; cat <<< \"$?\"",
                           "cat <<< ''",
                           "cat <<end\nстрока | (jobs)\nend\n",
                           "false; cat <<E\n$? \\$?\nE\n",
                           "false; cat <<'E'\n$?\nE\n",
                           "cat <<A <<B\none\nA\ntwo\nB\n",
                           "(cat <<E\ninside\nE\n) | tr a-z A-Z",
                           "echo one 3>&1 1>&2 2>&3; echo restored",
                           "echo hidden 1>&-; echo restored",
                           "exit 3",
                           NULL};
    for (size_t i = 0; cases[i]; i++) {
        char *args[] = {"bash", "--noprofile", "--norc", "-c", (char *)cases[i], NULL};
        Result ref = run_program(args, NULL, dir, 15);
        Result actual = shell(path, cases[i], NULL, dir);
        if (actual.status != ref.status || strcmp(actual.out, ref.out))
            fprintf(stderr, "Extended case: %s\n", cases[i]);
        check(actual, ref.status, ref.out);
        result_free(&ref);
    }
    Result r = shell(path, "ls /nonexistent > errors 2>&1; cat errors", NULL, dir);
    require(!*r.err && strstr(r.out, "nonexistent"), "stderr duplicated into file");
    check(r, 0, NULL);
    check(shell(path, "echo x 2> errors; echo after; cat errors", NULL, dir), 0, "x\nafter\n");
    check(shell(path, "false; echo status > result$?; cat result1", NULL, dir), 0, "status\n");
    check(shell(path, NULL, "cat <<E\nstdin body\nE\necho done\n", dir), 0, "stdin body\ndone\n");
    check(shell(path, NULL, "cat <<E\nunfinished\n", dir), 2, "");
    size_t length = 200000;
    char *large = malloc(length + 40);
    require(large != NULL, "large body allocation");
    strcpy(large, "cat <<E | wc -c\n");
    size_t prefix = strlen(large);
    memset(large + prefix, 'a', length);
    strcpy(large + prefix + length, "\nE\n");
    check(shell(path, NULL, large, dir), 0, "200001\n");
    free(large);
    struct timespec before, after;
    require(clock_gettime(CLOCK_MONOTONIC, &before) == 0, "clock");
    check(shell(path, "sleep 3 | sleep 1 & wait %1", NULL, dir), 0, "");
    require(clock_gettime(CLOCK_MONOTONIC, &after) == 0, "clock");
    double elapsed = after.tv_sec - before.tv_sec + (after.tv_nsec - before.tv_nsec) / 1e9;
    require(elapsed >= 2.8 && elapsed < 10, "wait must await all pipeline stages");
    check(shell(path, "sleep 777 | sleep 778 & kill %1; wait %1", NULL, dir), 143, "");
    for (int i = 0; i < 20; i++) {
        Result immediate = shell(path, "sleep 777 | sleep 778 & kill %1; jobs", NULL, dir);
        require(!strstr(immediate.out, "Running") && !strstr(immediate.out, "Stopped"),
                "jobs immediately after kill must reflect termination");
        check(immediate, 0, NULL);
    }
    const char *files[] = {"errors", "result1"};
    for (size_t i = 0; i < 2; i++) {
        char file[512];
        snprintf(file, sizeof(file), "%s/%s", dir, files[i]);
        require(unlink(file) == 0, "remove extended fixture");
    }
    puts("PASS: extended syntax execution, large here-doc and whole-pipeline wait");
}
static void complex_regressions(const char *path, const char *dir) {
    const char *cases[] = {"sh -c 'printf out; printf err >&2' >order 2>&1; cat order",
                           "sh -c 'printf out; printf err >&2' 2>&1 >order; cat order",
                           "echo hi > 2 >order; cat order",
                           "echo hi 3>extra 1>&3; echo restored; cat extra",
                           "echo hidden 1>&9; echo after; echo $?",
                           "echo hidden >&-; echo $?",
                           "cat 3<<< hello <&3",
                           "false || (cat <<< \"$?\" | tr 1 X)",
                           "cat <<A | cat <<B\nfirst\nA\nsecond\nB\n",
                           "cat <<'E F'\nE\n| ( ) ; # $HOME $?\nE F\n",
                           "cat <<''\n\n",
                           "false && cat <<E\nskipped\nE\necho $?",
                           "cat <<E\nlast\nE",
                           "cat <<E\none\\\ntwo\nE\n",
                           "(cat <<E\ninner\nE\n) >order; cat order",
                           "sleep 0.1 | sh -c 'exit 7' & wait %1; echo $?",
                           "false | true; echo $?; true | false; echo $?",
                           "sleep 0.05 & sleep 0.02 & wait %2; wait %1; echo $?",
                           NULL};
    for (size_t i = 0; cases[i]; i++) {
        char *args[] = {"bash", "--noprofile", "--norc", "-c", (char *)cases[i], NULL};
        Result ref = run_program(args, NULL, dir, 15);
        Result actual = shell(path, cases[i], NULL, dir);
        if (actual.status != ref.status || strcmp(actual.out, ref.out))
            fprintf(stderr, "Complex case: %s\n", cases[i]);
        check(actual, ref.status, ref.out);
        result_free(&ref);
    }
    const char *files[] = {"order", "extra", "2"};
    for (size_t i = 0; i < 3; i++) {
        char file[512];
        snprintf(file, sizeof(file), "%s/%s", dir, files[i]);
        require(unlink(file) == 0, "remove complex fixture");
    }
    puts("PASS: 18 complex comparisons: redirection order, heredoc and pipeline statuses");
}
int main(void) {
    char *path = shell_path();
    char dir[] = "/tmp/mysh-tests-XXXXXX";
    require(mkdtemp(dir) != NULL, "mkdtemp");
    equivalent(path);
    invalid(path);
    files(path, dir);
    statuses(path, dir);
    input_modes(path);
    check(shell(path, "echo \"$HOME\" \"`pwd`\" \"a\\tb\"", NULL, NULL), 0, "$HOME `pwd` a\\tb\n");
    puts("PASS: literal double quotes");
    descriptors(path, dir);
    background(path);
    builtins(path);
    dumps(path);
    extended(path, dir);
    complex_regressions(path, dir);
    check(shell(path, "seq 1 100000 | cat | cat | wc -l", NULL, NULL), 0, "100000\n");
    char chain[1024] = "echo pass";
    for (int i = 0; i < 80; i++)
        strcat(chain, " | cat");
    check(shell(path, chain, NULL, NULL), 0, "pass\n");
    puts("PASS: large and 81-stage pipelines");
    const char *names[] = {"first", "second", "sub", "program", "out", "out2"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        char file[512];
        snprintf(file, sizeof(file), "%s/%s", dir, names[i]);
        require(unlink(file) == 0, "remove test file");
    }
    require(rmdir(dir) == 0, "remove test directory");
    free(path);
    puts("PASS: all 13 functional groups (C)");
    return 0;
}
