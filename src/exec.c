/* Concurrent pipelines use a launch barrier before terminal access. */
#include "exec.h"
#include "builtins.h"
#include "redir.h"
#include "signals.h"
#include "util.h"
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
[[noreturn]] static void child_finish(Shell *sh, int result) {
    if (fflush(NULL) == EOF)
        result = 1;
    jobs_destroy(&sh->jobs, 1);
    _exit(result);
}
/* execve avoids execvp's implicit /bin/sh fallback for ENOEXEC files. */
[[noreturn]] static void external(char **a) {
    extern char **environ;
    if (strchr(a[0], '/')) {
        execve(a[0], a, environ);
        int e = errno;
        syserror(a[0]);
        _exit(e == ENOENT || e == ENOTDIR ? 127 : 126);
    }
    const char *path = getenv("PATH");
    if (!path)
        path = "/bin:/usr/bin";
    int saved = ENOENT;
    const char *p = path;
    for (;;) {
        const char *end = strchr(p, ':');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        char *file = mem(n + strlen(a[0]) + 3);
        if (n) {
            memcpy(file, p, n);
            file[n] = '/';
            strcpy(file + n + 1, a[0]);
        } else
            strcpy(file, a[0]);
        execve(file, a, environ);
        int e = errno;
        free(file);
        if (e != ENOENT && e != ENOTDIR) {
            saved = e;
            if (e != EACCES)
                break;
        }
        if (!end)
            break;
        p = end + 1;
    }
    errno = saved;
    syserror(a[0]);
    _exit(saved == ENOENT || saved == ENOTDIR ? 127 : 126);
}
static void flatten(const Node *n, const Node ***v, size_t *count) {
    if (n->kind == PIPELINE) {
        flatten(n->left, v, count);
        flatten(n->right, v, count);
    } else {
        *v = resize((void *)*v, (*count + 1) * sizeof(**v));
        (*v)[(*count)++] = n;
    }
}
static int group_set(pid_t pid, pid_t group) {
    if (setpgid(pid, group) < 0 && errno != EACCES && errno != ESRCH)
        return syserror("setpgid");
    return 0;
}
static int launch(Shell *sh, const Node *n, int background) {
    const Node **parts = NULL;
    size_t count = 0;
    flatten(n, &parts, &count);
    char *label = node_label(n);
    if (background) {
        size_t len = strlen(label);
        label = resize(label, len + 3);
        memcpy(label + len, " &", 3);
    }
    Job *job = jobs_add(&sh->jobs, label, background);
    free(label);
    int barrier[2];
    if (pipe(barrier) < 0) {
        free(parts);
        jobs_remove(&sh->jobs, job);
        return syserror("pipe");
    }
    int previous = -1, failed = 0;
    if (fflush(NULL) == EOF) {
        syserror("flush");
        failed = 1;
    }
    for (size_t i = 0; i < count && !failed; i++) {
        int next[2] = {-1, -1};
        if (i + 1 < count && pipe(next) < 0) {
            syserror("pipe");
            failed = 1;
            break;
        }
        pid_t pid = fork();
        if (pid < 0) {
            syserror("fork");
            fd_close(next[0]);
            fd_close(next[1]);
            failed = 1;
            break;
        }
        if (pid == 0) {
            pid_t group = sh->group ? sh->group : job->pgid ? job->pgid : getpid();
            if (group_set(0, group) || signals_child())
                _exit(126);
            fd_close(barrier[1]);
            char byte;
            ssize_t r;
            do {
                r = read(barrier[0], &byte, 1);
            } while (r < 0 && errno == EINTR);
            if (r < 0) {
                syserror("read");
                _exit(126);
            }
            fd_close(barrier[0]);
            if (previous >= 0 && fd_dup2(previous, 0))
                _exit(126);
            if (background && !sh->jobs.interactive && previous < 0) {
                int nullfd = open("/dev/null", O_RDONLY);
                if (nullfd < 0) {
                    syserror("/dev/null");
                    _exit(126);
                }
                if (fd_dup2(nullfd, 0))
                    _exit(126);
                if (nullfd != 0)
                    fd_close(nullfd);
            }
            if (next[1] >= 0 && fd_dup2(next[1], 1))
                _exit(126);
            fd_close(previous);
            fd_close(next[0]);
            fd_close(next[1]);
            /* Inherited table belongs to the parent: free, never signal it. */
            jobs_destroy(&sh->jobs, 0);
            sh->jobs = (Jobs){0};
            sh->group = group;
            const Node *part = parts[i];
            free(parts);
            if (redirect_apply(part->redir))
                child_finish(sh, 1);
            if (part->kind == SIMPLE) {
                if (builtin_known(part->argv[0]))
                    child_finish(sh, builtin_run(sh, part->argv, part->argc));
                external(part->argv);
            }
            int status = execute(sh, part->kind == SUB ? part->left : part);
            child_finish(sh, sh->exiting ? sh->exit_code : status);
        }
        jobs_process(job, pid);
        if (group_set(pid, sh->group ? sh->group : job->pgid))
            failed = 1;
        fd_close(previous);
        fd_close(next[1]);
        previous = next[0];
    }
    fd_close(previous);
    fd_close(barrier[0]);
    free(parts);
    if (!background && !failed && jobs_terminal(&sh->jobs, job->pgid))
        failed = 1;
    if (failed)
        for (size_t i = 0; i < job->count; i++)
            if (kill(job->procs[i].pid, SIGKILL) < 0 && errno != ESRCH)
                syserror("kill");
    fd_close(barrier[1]); /* EOF releases every child only after grouping/handoff. */
    if (failed) {
        if (job->count)
            (void)jobs_wait(&sh->jobs, job, !background);
        else
            jobs_remove(&sh->jobs, job);
        return 1;
    }
    if (background) {
        fprintf(stderr, "[%d] %ld\n", job->id, (long)job->pgid);
        return 0;
    }
    return jobs_wait(&sh->jobs, job, 1);
}
int execute(Shell *sh, const Node *n) {
    if (!n || sh->exiting)
        return sh->status;
    int s = 0;
    switch (n->kind) {
    case SEQUENCE:
        execute(sh, n->left);
        if (!sh->exiting)
            execute(sh, n->right);
        return sh->status;
    case BOTH:
    case EITHER:
        s = execute(sh, n->left);
        if (!sh->exiting && ((n->kind == BOTH && s == 0) || (n->kind == EITHER && s != 0)))
            s = execute(sh, n->right);
        break;
    case BACKGROUND:
        s = launch(sh, n->left, 1);
        break;
    case SIMPLE:
        if (builtin_known(n->argv[0])) {
            int saved[2];
            if (!n->redir)
                s = builtin_run(sh, n->argv, n->argc);
            else if (redirect_save(saved))
                s = 1;
            else {
                s = redirect_apply(n->redir) ? 1 : builtin_run(sh, n->argv, n->argc);
                if (redirect_restore(saved))
                    s = 1;
            }
            if (fflush(stdout) == EOF) {
                syserror(n->argv[0]);
                clearerr(stdout);
                s = 1;
            }
            break;
        }
        /* fall through */
    default:
        s = launch(sh, n, 0);
        break;
    }
    sh->status = s;
    return s;
}
