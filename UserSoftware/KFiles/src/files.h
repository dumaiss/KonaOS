/** The file browser: up to four windows, each with one folder. */
#ifndef FILES_H
#define FILES_H
#include "kos.h"
#include "kos/desktop.h"
#include "kos/fs.h"
#include "kos/ipc.h"
#include "kos/key.h"
#include "kos/xmem.h"
#include "zones.h"

/** Widgets of a window. */
enum { INFO = 1, LIST };
/** Commands, as the menus in window.c write them. The sort orders follow
 * each other. */
enum {
	OPEN = 1, OPEN_ARGS, OPEN_NEW, UP, NEW_FOLDER, RENAME, COPY, DELETE, INFORMATION,
	BY_NAME, BY_SIZE, BY_KIND, REFRESH, CLOSE
};

/** One entry of a folder. A page of memory holds ENTRIES of them. */
#define ENTRIES 255u
#define FOLDER 1u
#define SIZE_KNOWN 2u
struct entry {
	uint8_t flags, unused[3];
	uint32_t size;
	char name[KOS_NS_NAME_MAX];
};
_Static_assert(sizeof(struct entry) == 32u, "entry");

struct window {
	uint16_t id;     /* zero while free */
	char path[KOS_PATH_MAX];
	uint8_t count;   /* entries */
	uint8_t more;    /* the folder has more than ENTRIES */
	uint8_t parent;  /* one if row 0 leads to the folder above */
	uint8_t sort;    /* BY_NAME ... */
	uint8_t next;    /* place in order whose size is asked next */
	uint16_t row;    /* selected, or KV_NO_ROW */
	int memory;
	struct kview view;
	uint8_t order[ENTRIES]; /* entries as they are shown */
};
#define WINDOWS KV_WINDOWS_EACH
extern struct window window[WINDOWS];
extern struct window *front; /* null without a window */
extern uint8_t open_due;     /* KView wants a folder shown, 2: a program started, 3: with
			      * arguments that it has already */

/* folder.c. The page of a window may be open only between two calls of the
 * desktop library, because both use the same addresses. */
#define PAGE ((struct entry *)w->view.ptr)
/** Read the folder at w->path. Nothing changes if that fails at once. */
int folder_read(struct window *w);
void folder_sort(struct window *w);
/** Copy the entry in a row. Return zero for the row that leads up. */
uint8_t folder_entry(struct window *w, uint16_t row, struct entry *e);
/** Compare like the card, which does not tell capitals from small letters. */
int compare(const char *a, const char *b);
/** The part of a name after its last dot, or an empty text. */
const char *ending(const char *name);
/** Find a name. Return its row or KV_NO_ROW. */
uint16_t folder_find(struct window *w, const char *name);
/** Send rows to the list. */
int folder_rows(struct window *w, uint16_t first, uint8_t rows);
/** Learn a few sizes. Return one while there are more to learn. */
uint8_t folder_sizes(struct window *w);

/* window.c */
/** Show a folder: in the window that has it, a new one, or the front one. */
void window_folder(const char *path);
/** Go to another folder in the same window. selected may be null. */
void window_go(struct window *w, const char *path, const char *selected);
/** Read the folder again and keep the selection by its name, or select. */
void window_refresh(struct window *w, const char *select);
void window_close(struct window *w);
void window_sort(struct window *w, uint8_t by);
struct window *window_find(uint16_t id);

/* work.c */
/** Carry out a command, always with the selected row. */
void command(struct window *w, uint8_t what);
/** Start the program at path for KView. ask: it has no arguments yet. */
void start_for(const char *path, uint8_t ask);
/** Path of an entry. Return zero if it is too long. */
uint8_t join(char *to, const char *folder, const char *name);
/** An alert of a path and a sentence. */
void tell(const char *title, const char *path, const char *text);
const char *reason(int rc);
char *decimal(char *to, uint32_t value);
/** Copy a text whose room is known. Return its end. */
char *put(char *to, const char *from);

/* look.c */
/** Find out how a program wants to run. Return zero or an error. */
int look(const char *path, struct kv_start_as *as);

/* copy.c */
/** Copy a file to a new one and compare both. Return zero, KV_CANCEL, or an
 * error. What is incomplete has been deleted again. */
int copy_file(const char *from, const char *to);
#define DIFFERENT (-300)

/* main.c */
void handle(const struct kv_packet *e);
#endif
