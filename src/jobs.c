#include "shell.h"
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>

int jobs_terminal(Jobs *j, pid_t pgid) {
	if(!j->interactive) {
		return 0;
	}
	int r;
	do {
		r = tcsetpgrp(j->tty, pgid);
	} while(r < 0 && errno == EINTR);
	return r < 0 ? syserror("tcsetpgrp") : 0;
}
int jobs_init(Jobs *j, int interactive) {
	*j = (Jobs){.interactive = interactive, .tty = -1, .shell_pgid = getpid()};
	if(signals_setup(interactive)) {
		return 1;
	}
	if(!interactive) {
		return 0;
	}
	do {
		j->tty = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
	} while(j->tty < 0 && errno == EINTR);
	if(j->tty < 0) {
		return syserror("terminal dup");
	}
	if(setpgid(0, 0) < 0 && !(errno == EPERM && getpgrp() == getpid())) {
		return syserror("setpgid");
	}
	if(jobs_terminal(j, j->shell_pgid)) {
		return 1;
	}
	if(tcgetattr(j->tty, &j->modes) < 0) {
		return syserror("tcgetattr");
	}
	return 0;
}
Job *jobs_add(Jobs *j, const char *label, int background) {
	int id = 1;
	for(;; id++) {
		Job *p = j->head;
		while(p && p->id != id) {
			p = p->next;
		}
		if(!p) {
			break;
		}
	}
	Job *p = mem(sizeof(*p));
	p->id = id;
	p->label = copy(label);
	p->background = background;
	p->order = ++j->clock;
	p->next = j->head;
	j->head = p;
	return p;
}
void jobs_process(Job *j, pid_t pid) {
	j->procs = resize(j->procs, (j->count + 1) * sizeof(Process));
	j->procs[j->count++] = (Process){.pid = pid};
	if(!j->pgid) {
		j->pgid = pid;
	}
}
// если работает хотя бы один процесс, все задание еще Running
int job_state(const Job *j) {
	int live = 0, running = 0;
	for(size_t i = 0; i < j->count; i++) {
		if(!j->procs[i].done) {
			live++;
			if(!j->procs[i].stopped) {
				running++;
			}
		}
	}
	if(live == 0) {
		return 2;
	}
	if(running == 0) {
		return 1;
	}
	return 0;
}
int job_status(const Job *j) {
	if(!j->count) {
		return 1;
	}

	// последний процесс мог уже закончиться, ищем остановленный
	if(job_state(j) == 1) {
		for(size_t i = j->count; i > 0; i--) {
			if(!j->procs[i - 1].done && j->procs[i - 1].stopped) {
				return 128 + WSTOPSIG(j->procs[i - 1].status);
			}
		}
	}
	int s = j->procs[j->count - 1].status;
	if(WIFEXITED(s)) {
		return WEXITSTATUS(s);
	}
	if(WIFSIGNALED(s)) {
		return 128 + WTERMSIG(s);
	}
	if(WIFSTOPPED(s)) {
		return 128 + WSTOPSIG(s);
	}
	return 0;
}
static void update(Jobs *j, pid_t pid, int status) {
	for(Job *p = j->head; p; p = p->next) {
		for(size_t i = 0; i < p->count; i++) {
			if(p->procs[i].pid == pid) {
				int before = job_state(p);
				Process *q = &p->procs[i];
				q->status = status;
				q->done = WIFEXITED(status) || WIFSIGNALED(status);
				q->stopped = WIFSTOPPED(status);
				if(before != job_state(p)) {
					p->notified = 0;
					if(job_state(p) == 1) {
						p->order = ++j->clock;
					}
				}
				return;
			}
		}
	}
}
// забираем статусы детей, но не ждем их завершения
void jobs_poll(Jobs *j) {
	int s;
	pid_t p;
	for(;;) {
		p = waitpid(-1, &s, WNOHANG | WUNTRACED | WCONTINUED);
		if(p > 0) {
			update(j, p, s);
		} else if(p < 0 && errno == EINTR) {
			continue;
		} else {
			if(p < 0 && errno != ECHILD) {
				syserror("waitpid");
			}
			break;
		}
	}
}
void jobs_remove(Jobs *j, Job *p) {
	Job **q = &j->head;
	while(*q && *q != p) {
		q = &(*q)->next;
	}
	if(*q) {
		*q = p->next;
	}
	free(p->label);
	free(p->procs);
	free(p);
}
static Job *current(Jobs *j, Job *except) {
	Job *best = NULL;
	for(Job *p = j->head; p; p = p->next) {
		if(p != except && job_state(p) != 2 && (!best || p->order > best->order)) {
			best = p;
		}
	}
	return best;
}
Job *jobs_find(Jobs *j, const char *s) {
	if(!s || !strcmp(s, "%+")) {
		return current(j, NULL);
	}
	if(!strcmp(s, "%-")) {
		return current(j, current(j, NULL));
	}
	char *end;
	errno = 0;
	long n = strtol(s + (*s == '%'), &end, 10);
	if(errno || *end || n <= 0) {
		return NULL;
	}
	for(Job *p = j->head; p; p = p->next) {
		if(*s == '%' && p->id == n) {
			return p;
		}
		if(*s != '%') {
			for(size_t i = 0; i < p->count; i++) {
				if(p->procs[i].pid == n) {
					return p;
				}
			}
		}
	}
	return NULL;
}
void jobs_print(Jobs *j, int notify) {
	jobs_poll(j);
	Job *cur = current(j, NULL), *prev = current(j, cur);
	for(Job *p = j->head; p; p = p->next) {
		int state = job_state(p);
		if(notify && (!state || p->notified)) {
			continue;
		}
		char mark = ' ';
		if(p == cur) {
			mark = '+';
		} else if(p == prev) {
			mark = '-';
		}
		const char *name = "Running";
		if(state == 2) {
			name = "Done";
		} else if(state == 1) {
			name = "Stopped";
		}
		printf("[%d]%c  %-23s %s\n", p->id, mark, name, p->label);
		p->notified = 1;
	}

	Job *p = j->head;
	while(p) {
		Job *next = p->next;
		if(job_state(p) == 2 && p->notified) {
			jobs_remove(j, p);
		}
		p = next;
	}
}
void jobs_resume(Jobs *j, Job *p) {
	for(size_t i = 0; i < p->count; i++) {
		p->procs[i].stopped = 0;
	}
	p->order = ++j->clock;
	p->notified = 0;
}
int jobs_wait(Jobs *j, Job *p, int foreground) {
	int failed = 0;
	if(foreground && jobs_terminal(j, p->pgid)) {
		return 1;
	}
	while(job_state(p) == 0) {
		int s;
		pid_t pid = waitpid(-1, &s, WUNTRACED | WCONTINUED);
		if(pid > 0) {
			update(j, pid, s);
		} else if(errno == EINTR) {
			continue;
		} else {
			if(errno != ECHILD) {
				syserror("waitpid");
			}
			failed = 1;
			break;
		}
	}
	if(foreground && j->interactive) {
		if(job_state(p) == 1) {
			if(tcgetattr(j->tty, &p->modes) < 0) {
				syserror("tcgetattr");
			} else {
				p->has_modes = 1;
			}
		}
		if(jobs_terminal(j, j->shell_pgid)) {
			failed = 1;
		}
		int r;
		do {
			r = tcsetattr(j->tty, TCSADRAIN, &j->modes);
		} while(r < 0 && errno == EINTR);
		if(r < 0) {
			syserror("tcsetattr");
			failed = 1;
		}
	}
	int status = failed ? 1 : job_status(p);
	if(job_state(p) == 2) {
		jobs_remove(j, p);
	} else {
		p->background = 1;
	}
	return status;
}
int jobs_stopped(Jobs *j) {
	jobs_poll(j);
	for(Job *p = j->head; p; p = p->next) {
		if(job_state(p) == 1) {
			return 1;
		}
	}
	return 0;
}
void jobs_destroy(Jobs *j, int terminate) {
	if(terminate) {
		for(Job *p = j->head; p; p = p->next) {
			if(job_state(p) != 2) {

				if(kill(-p->pgid, SIGKILL) < 0 && errno != ESRCH) {
					syserror("kill");
				}
				for(size_t i = 0; i < p->count; i++) {
					if(!p->procs[i].done && kill(p->procs[i].pid, SIGKILL) < 0 && errno != ESRCH) {
						syserror("kill");
					}
				}
			}
		}
	}
	while(j->head) {
		Job *p = j->head;
		if(terminate) {
			for(size_t i = 0; i < p->count; i++) {
				if(!p->procs[i].done) {
					int s;
					pid_t r;
					do {
						r = waitpid(p->procs[i].pid, &s, 0);
					} while(r < 0 && errno == EINTR);
					if(r < 0 && errno != ECHILD) {
						syserror("waitpid");
					}
				}
			}
		}
		jobs_remove(j, p);
	}
	if(j->interactive && j->tty >= 0) {
		if(close(j->tty) < 0) {
			syserror("terminal close");
		}
		j->tty = -1;
	}
}

static volatile sig_atomic_t changed;
static volatile sig_atomic_t interrupted;
// в обработчике только ставим флаг, waitpid вызываем в обычном коде
static void child_event(int sig) {
	int saved = errno;
	(void)sig;
	changed = 1;
	errno = saved;
}
static void prompt_event(int sig) {
	int saved = errno;
	interrupted = sig;
	errno = saved;
}
static int install(int sig, void (*handler)(int), int flags) {
	struct sigaction a = {0};
	a.sa_handler = handler;
	a.sa_flags = flags;
	if(sigemptyset(&a.sa_mask) < 0 || sigaction(sig, &a, 0) < 0) {
		return syserror("sigaction");
	}
	return 0;
}
int signals_setup(int interactive) {

	// после SIGCHLD прерванная запись должна продолжиться
	if(install(SIGCHLD, child_event, SA_RESTART)) {
		return 1;
	}
	if(interactive) {
		int sigs[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU};
		for(unsigned i = 0; i < sizeof(sigs) / sizeof(*sigs); i++) {
			if(install(sigs[i], SIG_IGN, 0)) {
				return 1;
			}
		}
	}
	return 0;
}
int signals_child(void) {
	int sigs[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU, SIGCHLD, SIGPIPE};
	for(unsigned i = 0; i < sizeof(sigs) / sizeof(*sigs); i++) {
		if(install(sigs[i], SIG_DFL, 0)) {
			return 1;
		}
	}
	return 0;
}
int signals_prompt(int enabled) {
	if(install(SIGINT, enabled ? prompt_event : SIG_IGN, 0)) {
		return 1;
	}
	return install(SIGTSTP, enabled ? prompt_event : SIG_IGN, 0);
}
int signals_interrupt(void) {
	int sig = interrupted;
	interrupted = 0;
	return sig;
}
int signals_child_changed(void) {
	int flag = changed;
	changed = 0;
	return flag;
}
