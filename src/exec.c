#include "shell.h"
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <time.h>

[[noreturn]] static void child_finish(Shell *sh, int result) {
	if(fflush(NULL) == EOF) {
		result = 1;
	}
	jobs_destroy(&sh->jobs, 1);
	_exit(result);
}
static char **arguments(const Node *n, int status) {
	char **a = mem((n->argc + 1) * sizeof(*a));
	for(size_t i = 0; i < n->argc; i++) {
		a[i] = expand_status(n->argv[i], n->arg_status[i], status);
	}
	return a;
}
static void arguments_free(char **a) {
	for(size_t i = 0; a[i]; i++) {
		free(a[i]);
	}
	free(a);
}

[[noreturn]] static void external(char **a) {
	extern char **environ;
	if(strchr(a[0], '/')) {
		execve(a[0], a, environ);
		int e = errno;
		syserror(a[0]);
		_exit(e == ENOENT || e == ENOTDIR ? 127 : 126);
	}
	const char *path = getenv("PATH");
	if(!path) {
		path = "/bin:/usr/bin";
	}
	int saved = ENOENT;
	const char *p = path;
	for(;;) {
		const char *end = strchr(p, ':');
		size_t n = end ? (size_t)(end - p) : strlen(p);
		char *file = mem(n + strlen(a[0]) + 3);
		if(n) {
			memcpy(file, p, n);
			file[n] = '/';
			strcpy(file + n + 1, a[0]);
		} else {
			strcpy(file, a[0]);
		}
		execve(file, a, environ);
		int e = errno;
		free(file);
		if(e != ENOENT && e != ENOTDIR) {
			saved = e;
			if(e != EACCES) {
				break;
			}
		}
		if(!end) {
			break;
		}
		p = end + 1;
	}
	errno = saved;
	syserror(a[0]);
	_exit(saved == ENOENT || saved == ENOTDIR ? 127 : 126);
}
static void flatten(const Node *n, const Node ***v, size_t *count) {
	if(n->kind == PIPELINE) {
		flatten(n->left, v, count);
		flatten(n->right, v, count);
	} else {
		*v = resize((void *)*v, (*count + 1) * sizeof(**v));
		(*v)[(*count)++] = n;
	}
}
static int group_set(pid_t pid, pid_t group) {
	if(setpgid(pid, group) < 0 && errno != EACCES && errno != ESRCH) {
		return syserror("setpgid");
	}
	return 0;
}
// создаем все процессы конвейера, потом разрешаем им читать терминал
static int launch(Shell *sh, const Node *n, int background) {
	const Node **parts = NULL;
	size_t count = 0;
	flatten(n, &parts, &count);
	char *label = node_label(n);
	if(background) {
		size_t len = strlen(label);
		label = resize(label, len + 3);
		memcpy(label + len, " &", 3);
	}
	Job *job = jobs_add(&sh->jobs, label, background);
	free(label);
	int barrier[2];
	if(pipe(barrier) < 0) {
		free(parts);
		jobs_remove(&sh->jobs, job);
		return syserror("pipe");
	}
	int previous = -1, failed = 0;
	if(fflush(NULL) == EOF) {
		syserror("flush");
		failed = 1;
	}
	for(size_t i = 0; i < count && !failed; i++) {
		int next[2] = {-1, -1};
		if(i + 1 < count && pipe(next) < 0) {
			syserror("pipe");
			failed = 1;
			break;
		}
		pid_t pid = fork();
		if(pid < 0) {
			syserror("fork");
			fd_close(next[0]);
			fd_close(next[1]);
			failed = 1;
			break;
		}
		if(pid == 0) {
			pid_t group;
			if(sh->group != 0) {
				group = sh->group;
			} else if(job->pgid != 0) {
				group = job->pgid;
			} else {
				group = getpid();
			}
			if(group_set(0, group) || signals_child()) {
				_exit(126);
			}
			// ребенок только читает барьер, свой пишущий конец закрывает
			fd_close(barrier[1]);
			char byte;
			ssize_t r;
			do {
				r = read(barrier[0], &byte, 1);
			} while(r < 0 && errno == EINTR);
			if(r < 0) {
				syserror("read");
				_exit(126);
			}
			fd_close(barrier[0]);
			if(previous >= 0 && fd_dup2(previous, 0)) {
				_exit(126);
			}
			if(background && !sh->jobs.interactive && previous < 0) {
				int nullfd = open("/dev/null", O_RDONLY);
				if(nullfd < 0) {
					syserror("/dev/null");
					_exit(126);
				}
				if(fd_dup2(nullfd, 0)) {
					_exit(126);
				}
				if(nullfd != 0) {
					fd_close(nullfd);
				}
			}
			if(next[1] >= 0 && fd_dup2(next[1], 1)) {
				_exit(126);
			}
			fd_close(previous);
			fd_close(next[0]);
			fd_close(next[1]);

			// это копия таблицы родителя, процессы отсюда не завершаем
			jobs_destroy(&sh->jobs, 0);
			sh->jobs = (Jobs){0};
			sh->group = group;
			const Node *part = parts[i];
			free(parts);
			if(redirect_apply(part->redir, sh->status)) {
				child_finish(sh, 1);
			}
			if(part->kind == SIMPLE) {
				char **a = arguments(part, sh->status);
				if(builtin_known(a[0])) {
					int result = builtin_run(sh, a, part->argc);
					arguments_free(a);
					child_finish(sh, result);
				}
				external(a);
			}
			const Node *body = part;
			if(part->kind == SUB) {
				body = part->left;
			}
			int status = execute(sh, body);
			if(sh->exiting) {
				status = sh->exit_code;
			}
			child_finish(sh, status);
		}
		jobs_process(job, pid);
		if(group_set(pid, sh->group ? sh->group : job->pgid)) {
			failed = 1;
		}
		fd_close(previous);
		fd_close(next[1]);
		previous = next[0];
	}
	fd_close(previous);
	fd_close(barrier[0]);
	free(parts);
	if(!background && !failed && jobs_terminal(&sh->jobs, job->pgid)) {
		failed = 1;
	}
	if(failed) {
		for(size_t i = 0; i < job->count; i++) {
			if(kill(job->procs[i].pid, SIGKILL) < 0 && errno != ESRCH) {
				syserror("kill");
			}
		}
	}
	// закрыли канал — дети могут продолжать работу
	fd_close(barrier[1]);
	if(failed) {
		if(job->count) {
			(void)jobs_wait(&sh->jobs, job, !background);
		} else {
			jobs_remove(&sh->jobs, job);
		}
		return 1;
	}
	if(background) {
		fprintf(stderr, "[%d] %ld\n", job->id, (long)job->pgid);
		return 0;
	}
	return jobs_wait(&sh->jobs, job, 1);
}
int execute(Shell *sh, const Node *n) {
	if(!n || sh->exiting) {
		return sh->status;
	}
	int s = 0;
	switch(n->kind) {
	case SEQUENCE:
		execute(sh, n->left);
		if(!sh->exiting) {
			execute(sh, n->right);
		}
		return sh->status;
	case BOTH:
	case EITHER:
		s = execute(sh, n->left);
		if(!sh->exiting && ((n->kind == BOTH && s == 0) || (n->kind == EITHER && s != 0))) {
			s = execute(sh, n->right);
		}
		break;
	case BACKGROUND:
		s = launch(sh, n->left, 1);
		break;
	case SIMPLE: {
		char **a = arguments(n, sh->status);
		if(builtin_known(a[0])) {
			SavedFd *saved = NULL;
			if(!n->redir) {
				s = builtin_run(sh, a, n->argc);
			} else if(redirect_save(n->redir, &saved)) {
				s = 1;
			} else {
				int tty = sh->jobs.tty;
				for(SavedFd *p = saved; p; p = p->next) {
					if(p->target == tty && p->saved >= 0) {
						sh->jobs.tty = p->saved;
					}
				}
				if(redirect_apply(n->redir, sh->status) != 0) {
					s = 1;
				} else {
					s = builtin_run(sh, a, n->argc);
				}
				sh->jobs.tty = tty;
				if(redirect_restore(saved)) {
					s = 1;
				}
			}
			if(fflush(stdout) == EOF) {
				syserror(a[0]);
				clearerr(stdout);
				s = 1;
			}
			arguments_free(a);
			break;
		}
		arguments_free(a);
		s = launch(sh, n, 0);
		break;
	}
	default:
		s = launch(sh, n, 0);
		break;
	}
	sh->status = s;
	return s;
}

// подставляем статус перед выполнением, когда предыдущая команда уже закончилась
char *expand_status(const char *text, const char *mask, int status) {
	char number[32];
	snprintf(number, sizeof(number), "%d", status);
	size_t length = strlen(text), digits = strlen(number), used = 0;
	char *out = mem(length * (digits + 1) + 1);
	for(size_t i = 0; i < length; i++) {
		if(mask && mask[i] == '1' && text[i] == '$' && text[i + 1] == '?') {
			memcpy(out + used, number, digits);
			used += digits;
			i++;
		} else {
			out[used++] = text[i];
		}
	}
	return out;
}
char *expand_body(const char *text, int status) {
	size_t length = strlen(text), used = 0;
	char *plain = mem(length + 1), *mask = mem(length + 1);
	memset(mask, '0', length);
	for(size_t i = 0; i < length; i++) {
		if(text[i] == '\\' && strchr("\\$`\n", text[i + 1]) && text[i + 1]) {
			i++;
			if(text[i] != '\n') {
				plain[used++] = text[i];
			}
		} else {
			if(text[i] == '$' && text[i + 1] == '?') {
				mask[used] = '1';
			}
			plain[used++] = text[i];
		}
	}
	char *out = expand_status(plain, mask, status);
	free(plain);
	free(mask);
	return out;
}

int fd_close(int fd) {
	if(fd < 0) {
		return 0;
	}
	if(close(fd) < 0) {
		return syserror("close");
	}
	return 0;
}
int fd_dup2(int from, int to) {
	int r;
	do {
		r = dup2(from, to);
	} while(r < 0 && errno == EINTR);
	return r < 0 ? syserror("dup2") : 0;
}

// большой here-doc сначала пишем во временный файл, чтобы не заполнить pipe
static int here_file(const char *text, int newline) {
	char path[] = "/tmp/mysh-here-XXXXXX";
	int fd = mkstemp(path);
	if(fd < 0) {
		syserror("here-document");
		return -1;
	}
	if(unlink(path) < 0) {
		syserror("unlink");
		close(fd);
		return -1;
	}
	size_t left = strlen(text);
	while(left) {
		ssize_t n = write(fd, text, left);
		if(n < 0 && errno == EINTR) {
			continue;
		}
		if(n <= 0) {
			syserror("here-document write");
			close(fd);
			return -1;
		}
		text += n;
		left -= (size_t)n;
	}
	if(newline) {
		ssize_t n;
		do {
			n = write(fd, "\n", 1);
		} while(n < 0 && errno == EINTR);
		if(n != 1) {
			syserror("here-string write");
			close(fd);
			return -1;
		}
	}
	if(lseek(fd, 0, SEEK_SET) < 0) {
		syserror("lseek");
		close(fd);
		return -1;
	}
	return fd;
}
int redirect_apply(const Redirect *r, int status) {
	for(; r; r = r->next) {
		if(r->kind == DUP_IN || r->kind == DUP_OUT) {
			if(!strcmp(r->path, "-")) {
				if(close(r->fd) < 0 && errno != EBADF) {
					return syserror("close");
				}
			} else if(fd_dup2(atoi(r->path), r->fd)) {
				return 1;
			}
			continue;
		}
		char *word;
		if(r->kind == HEREDOC) {
			if(r->expand_body) {
				word = expand_body(r->body, status);
			} else {
				word = copy(r->body);
			}
		} else {
			word = expand_status(r->path, r->status, status);
		}
		int fd;
		if(r->kind == HEREDOC || r->kind == HERESTRING) {
			fd = here_file(word, r->kind == HERESTRING);
		} else {
			int flags;
			if(r->kind == IN) {
				flags = O_RDONLY;
			} else if(r->kind == APP) {
				flags = O_WRONLY | O_CREAT | O_APPEND;
			} else {
				flags = O_WRONLY | O_CREAT | O_TRUNC;
			}
			do {
				fd = open(word, flags, 0666);
			} while(fd < 0 && errno == EINTR);
			if(fd < 0) {
				syserror(word);
			}
		}
		free(word);
		if(fd < 0) {
			return 1;
		}
		if(fd_dup2(fd, r->fd)) {
			fd_close(fd);
			return 1;
		}
		if(fd != r->fd && fd_close(fd)) {
			return 1;
		}
	}
	return 0;
}
int redirect_save(const Redirect *r, SavedFd **saved) {
	*saved = NULL;

	// копии fd не должны совпасть с номерами из команды
	int high = 10;
	for(const Redirect *p = r; p; p = p->next) {
		if(p->fd >= high) {
			high = p->fd;
		}
		if((p->kind == DUP_IN || p->kind == DUP_OUT) && strcmp(p->path, "-")) {
			int source = atoi(p->path);
			if(source > high) {
				high = source;
			}
		}
	}
	if(high == INT_MAX) {
		errno = EMFILE;
		return syserror("descriptor backup");
	}
	if(fflush(NULL) == EOF) {
		return syserror("flush");
	}
	for(; r; r = r->next) {
		SavedFd *p = *saved;
		while(p && p->target != r->fd) {
			p = p->next;
		}
		if(p) {
			continue;
		}
		int fd;
		do {
			fd = fcntl(r->fd, F_DUPFD_CLOEXEC, high + 1);
		} while(fd < 0 && errno == EINTR);
		if(fd < 0 && errno != EBADF) {
			syserror("descriptor backup");
			redirect_restore(*saved);
			*saved = NULL;
			return 1;
		}
		p = mem(sizeof(*p));
		p->target = r->fd;
		p->saved = fd;
		p->flags = fd < 0 ? 0 : fcntl(r->fd, F_GETFD);
		p->next = *saved;
		*saved = p;
	}
	return 0;
}
int redirect_restore(SavedFd *saved) {
	int result = 0;
	if(fflush(NULL) == EOF) {
		result = 1;
	}
	clearerr(stdout);
	clearerr(stderr);
	while(saved) {
		SavedFd *next = saved->next;
		if(saved->saved < 0) {
			if(close(saved->target) < 0 && errno != EBADF) {
				result = syserror("close");
			}
		} else {
			if(fd_dup2(saved->saved, saved->target)) {
				result = 1;
			} else if(fcntl(saved->target, F_SETFD, saved->flags) < 0) {
				result = syserror("restore descriptor flags");
			}
			if(fd_close(saved->saved)) {
				result = 1;
			}
		}
		free(saved);
		saved = next;
	}
	return result;
}

int builtin_known(const char *s) {
	const char *names[] = {"cd", "pwd", "echo", "help", "exit", "jobs",
						   "fg", "bg",	"kill", "wait", NULL};
	for(int i = 0; names[i]; i++) {
		if(!strcmp(s, names[i])) {
			return 1;
		}
	}
	return 0;
}
static int usage(const char *s) {
	error(s, "invalid arguments");
	return 2;
}
static int number(const char *s, long *n) {
	char *e;
	errno = 0;
	*n = strtol(s, &e, 10);
	return !errno && e != s && !*e;
}
static int signal_number(const char *s) {
	long n;
	if(number(s, &n)) {
		return n >= 0 && n < 128 ? (int)n : -1;
	}
	if(!strncmp(s, "SIG", 3)) {
		s += 3;
	}
	struct {
		const char *name;
		int value;
	} names[] = {{"HUP", SIGHUP},		{"INT", SIGINT},   {"QUIT", SIGQUIT}, {"ILL", SIGILL},
				 {"ABRT", SIGABRT},		{"FPE", SIGFPE},   {"KILL", SIGKILL}, {"SEGV", SIGSEGV},
				 {"PIPE", SIGPIPE},		{"ALRM", SIGALRM}, {"TERM", SIGTERM}, {"USR1", SIGUSR1},
				 {"USR2", SIGUSR2},		{"CHLD", SIGCHLD}, {"CONT", SIGCONT}, {"STOP", SIGSTOP},
				 {"TSTP", SIGTSTP},		{"TTIN", SIGTTIN}, {"TTOU", SIGTTOU}, {"BUS", SIGBUS},
				 {"TRAP", SIGTRAP},		{"URG", SIGURG},   {"XCPU", SIGXCPU}, {"XFSZ", SIGXFSZ},
				 {"VTALRM", SIGVTALRM}, {"PROF", SIGPROF}, {NULL, 0}};
	for(int i = 0; names[i].name; i++) {
		if(!strcmp(s, names[i].name)) {
			return names[i].value;
		}
	}
	return -1;
}

// немного ждем изменения статуса, чтобы jobs не показал старое состояние
static void settle_signals(Jobs *j, Job **targets, size_t count, int sig) {
	int stopping = sig == SIGSTOP || sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU;
	int ending = sig == SIGTERM || sig == SIGHUP || sig == SIGKILL;
	if(!stopping && !ending) {
		return;
	}
	for(int attempt = 0; attempt < 100; attempt++) {
		jobs_poll(j);
		int pending = 0;
		for(size_t i = 0; i < count; i++) {
			int state = job_state(targets[i]);
			if(ending ? state != 2 : state == 0) {
				pending = 1;
			}
		}
		if(!pending) {
			return;
		}
		struct timespec delay = {0, 2000000};
		while(nanosleep(&delay, &delay) < 0 && errno == EINTR) {
		}
	}
	jobs_poll(j);
}
int builtin_run(Shell *sh, char **a, size_t c) {
	const char *name = a[0];
	Jobs *j = &sh->jobs;
	if(!strcmp(name, "cd")) {
		if(c > 2 || (c == 2 && !strcmp(a[1], "-"))) {
			return usage(name);
		}
		const char *p = c == 2 ? a[1] : getenv("HOME");
		if(!p) {
			error(name, "HOME is not set");
			return 1;
		}
		return chdir(p) < 0 ? syserror(name) : 0;
	}
	if(!strcmp(name, "pwd")) {
		if(c != 1) {
			return usage(name);
		}
		size_t size = 256;
		char *p = NULL;
		for(;;) {
			p = resize(p, size);
			if(getcwd(p, size)) {
				break;
			}
			if(errno != ERANGE) {
				free(p);
				return syserror(name);
			}
			size *= 2;
		}
		int r = puts(p);
		free(p);
		return r == EOF ? syserror(name) : 0;
	}
	if(!strcmp(name, "echo")) {
		int no = c > 1 && !strcmp(a[1], "-n");
		size_t start = no ? 2 : 1;
		for(size_t i = start; i < c; i++) {
			if(i > start && putchar(' ') == EOF) {
				return syserror(name);
			}
			if(fputs(a[i], stdout) == EOF) {
				return syserror(name);
			}
		}
		if(!no && putchar('\n') == EOF) {
			return syserror(name);
		}
		return 0;
	}
	if(!strcmp(name, "help")) {
		if(c != 1) {
			return usage(name);
		}
		return puts("cd [dir] - change directory\npwd - current directory\necho [-n] [args] - "
					"print arguments\nhelp - this help\nexit [code] - exit shell\njobs - list "
					"jobs\nfg [pid|%n] - foreground job\nbg [pid|%n] - continue job\nkill [-s "
					"SIGNAL|-SIGNAL] target ... - send signal\nwait [pid|%n] - wait for jobs") < 0
				   ? syserror(name)
				   : 0;
	}
	if(!strcmp(name, "exit")) {
		if(c > 2) {
			return usage(name);
		}
		long n = sh->status;
		if(c == 2 && !number(a[1], &n)) {
			error(name, "numeric argument required");
			n = 2;
		}
		if(jobs_stopped(j) && !sh->exit_warned) {
			sh->exit_warned = 1;
			error(name, "there are stopped jobs; repeat exit to leave");
			return 1;
		}
		sh->exiting = 1;
		sh->exit_code = (int)((n % 256 + 256) % 256);
		return sh->exit_code;
	}
	if(!strcmp(name, "jobs")) {
		if(c != 1) {
			return usage(name);
		}
		jobs_print(j, 0);
		return 0;
	}
	if(!strcmp(name, "fg") || !strcmp(name, "bg")) {
		long pid;
		if(c > 2 ||
		   (c == 2 && a[1][0] != '%' && (!number(a[1], &pid) || pid <= 0 || pid > INT_MAX))) {
			return usage(name);
		}
		if(!j->interactive) {
			error(name, "job control is disabled");
			return 1;
		}
		jobs_poll(j);
		Job *p = jobs_find(j, c == 2 ? a[1] : NULL);
		if(!p || job_state(p) == 2) {
			error(name, "no such job");
			return 1;
		}
		int fg = !strcmp(name, "fg");
		if(fg) {
			if(puts(p->label) == EOF || fflush(stdout) == EOF) {
				return syserror(name);
			}
			if(jobs_terminal(j, p->pgid)) {
				return 1;
			}
			if(p->has_modes && tcsetattr(j->tty, TCSADRAIN, &p->modes) < 0) {
				syserror("tcsetattr");
				jobs_terminal(j, j->shell_pgid);
				return 1;
			}
		}
		if(kill(-p->pgid, SIGCONT) < 0) {
			if(fg) {
				jobs_terminal(j, j->shell_pgid);
			}
			return syserror(name);
		}
		jobs_resume(j, p);
		p->background = !fg;
		if(fg) {
			return jobs_wait(j, p, 1);
		}
		if(printf("[%d] Running  %s\n", p->id, p->label) < 0) {
			return syserror(name);
		}
		return 0;
	}
	if(!strcmp(name, "kill")) {
		int sig = SIGTERM;
		size_t i = 1;
		if(i < c && !strcmp(a[i], "-s")) {
			if(i + 1 >= c) {
				return usage(name);
			}
			sig = signal_number(a[i + 1]);
			i += 2;
		} else if(i < c && a[i][0] == '-') {
			sig = signal_number(a[i++] + 1);
		}
		if(sig < 0 || i == c) {
			return usage(name);
		}
		int result = 0;
		Job **targets = mem((c - i) * sizeof(*targets));
		size_t target_count = 0;
		jobs_poll(j);
		for(; i < c; i++) {
			pid_t pid;
			Job *target_job = NULL;
			long n;
			if(a[i][0] == '%') {
				Job *p = jobs_find(j, a[i]);
				if(!p) {
					error(name, "no such job");
					result = 1;
					continue;
				}
				pid = -p->pgid;
				target_job = p;
			} else if(!number(a[i], &n) || n < INT_MIN || n > INT_MAX) {
				result = usage(name);
				continue;
			} else {
				pid = (pid_t)n;
			}
			if(kill(pid, sig) < 0) {
				result = syserror(name);
				continue;
			}
			if(target_job) {
				targets[target_count++] = target_job;
			}
			if(target_job && (sig == SIGTERM || sig == SIGHUP)) {

				// остановленному процессу нужен CONT, иначе TERM останется ждать
				if(kill(pid, SIGCONT) < 0 && errno != ESRCH) {
					result = syserror(name);
				}
				for(size_t k = 0; k < target_job->count; k++) {
					target_job->procs[k].stopped = 0;
				}
			} else if(target_job && sig == SIGCONT) {
				for(size_t k = 0; k < target_job->count; k++) {
					target_job->procs[k].stopped = 0;
				}
			}
		}
		settle_signals(j, targets, target_count, sig);
		free(targets);
		return result;
	}
	if(!strcmp(name, "wait")) {
		if(c > 2) {
			return usage(name);
		}
		jobs_poll(j);
		if(c == 2) {
			Job *p = jobs_find(j, a[1]);
			if(!p) {
				error(name, "not a child job");
				return 127;
			}
			return jobs_wait(j, p, 0);
		}
		Job *p = j->head;
		while(p) {
			Job *next = p->next;
			if(job_state(p) != 1) {
				(void)jobs_wait(j, p, 0);
			}
			p = next;
		}
		return 0;
	}
	return 127;
}
