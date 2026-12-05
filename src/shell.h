#ifndef SHELL_H
#define SHELL_H
#include <stddef.h>
#include <sys/types.h>
#include <termios.h>

void *mem(size_t n);
void *resize(void *p, size_t n);
char *copy(const char *s);
void error(const char *where, const char *message);
int syserror(const char *where);
void print_quoted(const char *s);

typedef enum {
	WORD,
	PIPE,
	AMP,
	SEMI,
	AND,
	OR,
	LP,
	RP,
	IN,
	OUT,
	APP,
	END,
	IO_NUMBER,
	DUP_IN,
	DUP_OUT,
	HEREDOC,
	HERESTRING
} Kind;
typedef struct {
	Kind kind;
	char *text;
	size_t pos;
	int plain;
	char *status;
	char *body;
	int heredoc;
} Token;
typedef struct {
	Token *v;
	size_t n;
	char *error;
	int incomplete;
} Tokens;
Tokens lex(const char *s);
void tokens_free(Tokens *t);
void tokens_dump(const Tokens *t);

typedef struct Redirect {
	Kind kind;
	char *path;
	int fd, explicit_fd;
	char *status;
	char *body;
	int expand_body;
	struct Redirect *next;
} Redirect;
typedef enum { SIMPLE, SUB, PIPELINE, BOTH, EITHER, SEQUENCE, BACKGROUND } NodeKind;
typedef struct Node {
	NodeKind kind;
	struct Node *left, *right;
	char **argv;
	char **arg_status;
	size_t argc;
	Redirect *redir;
} Node;
Node *parse(const Tokens *t, char **error);
void node_free(Node *n);
void node_dump(const Node *n, int depth);
char *node_label(const Node *n);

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

typedef struct {
	Jobs jobs;
	int status, exiting, exit_code, exit_warned;
	pid_t group;
} Shell;
int execute(Shell *sh, const Node *n);

char *expand_status(const char *text, const char *mask, int status);
char *expand_body(const char *text, int status);

typedef struct SavedFd {
	int target, saved, flags;
	struct SavedFd *next;
} SavedFd;
int redirect_apply(const Redirect *r, int status);
int redirect_save(const Redirect *r, SavedFd **saved);
int redirect_restore(SavedFd *saved);
int fd_close(int fd);
int fd_dup2(int from, int to);

int builtin_known(const char *name);
int builtin_run(Shell *sh, char **argv, size_t argc);

enum { HISTORY_LIMIT = 500 };
typedef struct {
	char **items;
	size_t count;
} History;
int history_add(History *history, const char *text);
const char *history_get(const History *history, size_t index);
void history_free(History *history);

typedef struct {
	size_t start, end;
	char *replacement;
	char **matches;
	size_t count;
} Completion;
int completion_find(const char *line, size_t cursor, Completion *result);
void completion_free(Completion *result);

enum { EDITOR_LINE = 1, EDITOR_EOF = 0, EDITOR_ERROR = -1, EDITOR_CANCEL = -2, EDITOR_SIGNAL = -3 };
int editor_readline(const char *prompt, const History *history, char **line, int *signal_number,
					void (*tick)(void *), void *context);

int signals_setup(int interactive);
int signals_child(void);
int signals_prompt(int enabled);
int signals_interrupt(void);
int signals_child_changed(void);

#endif
