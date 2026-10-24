/* Job table owns process status, terminal handoff and child collection. */
#ifndef JOBS_H
#define JOBS_H
#include <sys/types.h>
#include <termios.h>
#include <stddef.h>
typedef struct {
    pid_t pid;
    int status, done, stopped;
} Process;
typedef struct Job {
    int id, background, notified;
    unsigned long order;
    pid_t pgid;
    char *label;
    Process *procs;
    size_t count;
    struct termios modes;
    int has_modes;
    struct Job *next;
} Job;
typedef struct {
    Job *head;
    unsigned long clock;
    int interactive, tty;
    pid_t shell_pgid;
    struct termios modes;
} Jobs;
int jobs_init(Jobs *j, int interactive);
Job *jobs_add(Jobs *j, const char *label, int background);
void jobs_process(Job *j, pid_t pid);
void jobs_poll(Jobs *j);
int job_state(const Job *j);
int job_status(const Job *j);
void jobs_remove(Jobs *j, Job *job);
void jobs_print(Jobs *j, int notify);
Job *jobs_find(Jobs *j, const char *spec);
int jobs_wait(Jobs *j, Job *job, int foreground);
void jobs_resume(Jobs *j, Job *job);
int jobs_terminal(Jobs *j, pid_t pgid);
void jobs_destroy(Jobs *j, int terminate);
int jobs_stopped(Jobs *j);
#endif
