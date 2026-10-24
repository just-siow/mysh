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
                              "echo before; echo hi 2> out",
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
    require(strstr(r.out, "WORD [ab c]") != NULL, "token dump");
    check(r, 0, NULL);
    char *ast[] = {(char *)path, "--dump-ast", "-c", "echo x && (echo y | cat)", NULL};
    r = run_program(ast, NULL, NULL, 15);
    require(strstr(r.out, "AND") && strstr(r.out, "SUBSHELL") && strstr(r.out, "PIPE") &&
                strstr(r.out, "SIMPLE"),
            "AST dump");
    check(r, 0, NULL);
    puts("PASS: token and AST dumps");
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
    puts("PASS: all 11 functional groups (C)");
    return 0;
}
