/* Async-signal-safe notification; waitpid is performed outside the handler. */
#include "signals.h"
#include "util.h"
#include <signal.h>
#include <errno.h>
static volatile sig_atomic_t changed;
static void child_event(int sig) { int saved=errno; (void)sig;changed=1;errno=saved; }
static int install(int sig,void (*handler)(int),int flags) {
    struct sigaction a={0};a.sa_handler=handler;a.sa_flags=flags;
    if(sigemptyset(&a.sa_mask)<0 || sigaction(sig,&a,0)<0) return syserror("sigaction");
    return 0;
}
int signals_setup(int interactive) {
    if(install(SIGCHLD,child_event,0)) return 1;
    if(interactive) { int sigs[]={SIGINT,SIGQUIT,SIGTSTP,SIGTTIN,SIGTTOU};
        for(unsigned i=0;i<sizeof(sigs)/sizeof(*sigs);i++) if(install(sigs[i],SIG_IGN,0)) return 1;
    }return 0;
}
int signals_child(void) {
    int sigs[]={SIGINT,SIGQUIT,SIGTSTP,SIGTTIN,SIGTTOU,SIGCHLD,SIGPIPE};
    for(unsigned i=0;i<sizeof(sigs)/sizeof(*sigs);i++) if(install(sigs[i],SIG_DFL,0)) return 1;
    return 0;
}
