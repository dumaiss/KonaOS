/** Shared by main.c and act.c only. */
#ifndef KDESK_ACT_H
#define KDESK_ACT_H
#include "desk.h"

extern int timer;
extern struct ui_event e;   /* the one being handled */
extern uint8_t about;       /* show the panel without an alert */

/** Follow an outline. */
void tracking(void);
/** Commands of the menus, their keys and the boxes. LAUNCH if a program
 * needs the screen. */
int act(uint16_t command);
/** A press or the wheel outside the menus. */
int pointer(void);
#endif
