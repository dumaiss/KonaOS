/** Windows that belong to connected programs. */
#ifndef KVIEW_CLIENTS_H
#define KVIEW_CLIENTS_H
#include "launch.h"
#include "link.h"

/** Private record beside desk.slot[FOLDERS+i]. x, y and active are the
 * values that the program knows. Whatever differs from the desktop is sent
 * when its ring has room, so only the latest state ever travels. */
struct program_window {
    uint16_t id;
    uint8_t owner;  /* client number plus one, zero if free */
    uint8_t active, close;
    int x,y;
    char title[KV_TITLE_MAX+1];
};
extern struct program_window window[PROGRAMS];

/** Reasons that still need a turn: the KOS_EV_* and KV_* bits plus this
 * one in the place of INPUT. They wait while a menu, drag or panel owns
 * the pixels. */
#define WORK_EVENTS KOS_EV_INPUT
extern uint8_t work;

/** Handle all noted work once, with at most LINK_BATCH commands of each
 * program. No menu, drag or panel may be open. Return zero or a graphics
 * error. */
int clients_turn(void);
/** Note a click on the close box. */
int client_ask(uint8_t id);
/** Start the chosen program beside the desktop. Return zero, or ALERT with
 * the reason in job.request. */
int client_start(uint8_t id);
/** Start the program frozen in job beside the desktop. Zero or an error. */
int client_launch(void);
#endif
