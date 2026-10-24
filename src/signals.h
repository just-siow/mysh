/* Only a sig_atomic_t flag is changed by the SIGCHLD handler. */
#ifndef SIGNALS_H
#define SIGNALS_H
int signals_setup(int interactive);
int signals_child(void);
#endif
