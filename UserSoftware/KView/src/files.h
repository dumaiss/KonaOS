#ifndef KVIEW_FILES_H
#define KVIEW_FILES_H
#include "launch.h"

#define FILES 302

/** Copy uses at most two local handles and borrows the idle preview buffer.
 * Stage zero owns neither handles nor workspace. The first error survives
 * unwinding and both names remain in job until modal dismissal. */
struct file_copy {
    unsigned long length, left;
    int source, target, status;
    uint8_t stage, verifying, may_exist;
};
extern struct file_copy copy;
enum { COPY_CANCELLED=1, COPY_SHORT, COPY_MISMATCH };

enum {
    SOURCE_PRECHECK=1, SOURCE_STAT, SOURCE_OPEN, SOURCE_LENGTH, SOURCE_REWIND, TARGET_CREATE,
    DATA_READ, DATA_WRITE, SOURCE_END, TARGET_SYNC, TARGET_CLOSE,
    CHECK_OPEN, CHECK_LENGTH, CHECK_SOURCE_REWIND, CHECK_TARGET_REWIND,
    CHECK_SOURCE, CHECK_TARGET, CHECK_SOURCE_END, CHECK_TARGET_END,
    FINISH_TARGET, FINISH_SOURCE
};

struct file_modal {
    uint8_t operation, form, directory, draft_full;
};
extern struct file_modal file_modal;
enum { NAME_FORM=1, DELETE_FORM, COPYING, OUTCOME };
extern const struct ui_rect file_button;

void copy_begin(void);
void copy_release(int *handle);
int copy_exact(int rc, int expected);
unsigned int copy_chunk(unsigned int cap);
int copy_rewind(int handle);

int copy_turn(void);
void copy_abort(int status);
/** The renderer borrows permanent or stack text synchronously. */
int file_save(uint8_t restore);
int file_panel(const char *title, const char *path, const char *message, const char *action);
int file_field(const char *message);
int file_progress(void);
int file_post(void);
const char *file_reason(int rc);
int file_outcome(const char *title, const char *path, const char *message);
int file_current(struct kfs_stat *st);
int file_begin(uint8_t cmd, uint8_t id);
int file_name_form(const char *message);
int file_edit_again(const char *message);
int file_finish(const char *path, int status, uint8_t applied, const char *title);
int file_apply(void);
int file_turn(struct ui_menu *menu, const struct ui_event *event, int timer);

#endif
