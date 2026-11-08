#ifndef SIGNALS_H
#define SIGNALS_H
int signals_setup(int interactive);
int signals_child(void);
int signals_prompt(int enabled);
int signals_interrupt(void);
int signals_child_changed(void);
#endif
