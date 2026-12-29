#ifndef KVIEW_LAUNCH_H
#define KVIEW_LAUNCH_H
#include "scene.h"

enum { ABOUT=1, QUIT, OPEN, NEW, UP, RELOAD, PATH, CLOSE, ARGS, FULL, BACK, CLEAR, LIST, ICONS, SELECT,
       MKDIR, RENAME, COPY, DELETE, INFO, MOVE, START, FOCUS };
enum { LAUNCH=300, EDIT, ALERT=303 };
extern struct ui_item available[START-OPEN+1];
#define disabled(cmd) available[(cmd)-OPEN].disabled
extern uint8_t chosen, click;

/** All launch data stays visible when a scene or glyph replaces this code.
 * The two snapshot indices are stable until both lists are refreshed. */
struct launch {
    char request[KOS_PATH_MAX], args[KOS_STARTUP_TAIL_MAX+1], cwd[KOS_PATH_MAX];
    uint8_t slot, index, flags, kind;
};
extern struct launch job;

void align_view(uint8_t id);
int load(uint8_t id, uint8_t refresh);
void create(uint8_t id, const char *path);
int about(uint8_t restore, char *path);
int command(uint8_t cmd, uint8_t id);
int edit(int key);
int prepare(void);
void result(int rc, uint16_t status, int restore);
#endif
