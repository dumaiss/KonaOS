/** Shared by main.c, start.c and act.c only. */
#ifndef KDESK_ACT_H
#define KDESK_ACT_H
#include "desk.h"

extern struct ui_event e;   /* the one being handled */
extern struct mouse state;  /* what the next event is made of */
extern uint8_t held;        /* its buttons in the last one */
extern uint8_t about;       /* show the panel without an alert */
/** Return to Shell: with programs that run, the panel asks first. */
uint8_t may_leave(void);

/** Follow an outline. */
void tracking(void);
/** Commands of the menus, their keys and the boxes. LAUNCH if a program
 * needs the screen. */
int act(uint16_t command);
/** A press or the wheel outside the menus. */
int pointer(void);
/** Use the screen until the user leaves, a program needs it (LAUNCH) or an
 * error. */
int session(int keys, uint8_t resume);
int settle(int keys, uint8_t *wait_up);
/** Take what mouse and keyboard have. Return one for a new event. */
int desk_poll(void);
int desk_look(void);
#endif
