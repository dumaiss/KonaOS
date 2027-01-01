#ifndef KVIEW_SCENE_H
#define KVIEW_SCENE_H
#include "kos.h"
#include "kos/ui.h"

#define ITEMS 64
/** The first slots of desk are KView's folders and index view[]. The rest
 * belong to connected programs and index window[] from zero. */
#define FOLDERS 4
#define PROGRAMS (UI_WINDOWS-FOLDERS)
#define IS_FOLDER(id) ((id)<FOLDERS)
#define NONE 255
enum { DOCUMENT_TILE=0, FOLDER_TILE=32, EXE_TILE=64, APP_TILE=65 };
/** A row index is valid only within this immutable listing. The extra
 * record detects overflow. Directory state is never shared between slots. */
struct view {
    uint8_t icons, first, selected, saved_first, count, rows, step;
    char path[KOS_PATH_MAX];
    struct kos_ns_entry entries[ITEMS+1];
};
extern struct ui_windows desk;
extern struct view view[FOLDERS];
extern struct ui_scroll thumb;
uint8_t free_slot(void);
uint8_t other_writable(uint8_t id);
uint8_t rowof(uint8_t step, uint8_t index);
void position(uint8_t id, int row);
/** Relative row before position changes, consumed by synchronous scroll. */
extern uint8_t prior_row;
/** Next row to consider in the current preview pass for each slot. */
extern uint8_t preview_next[FOLDERS];
/** Bit per slot whose backing media invalidated the current snapshot. */
extern uint8_t preview_lost;
/** Transient workspace for APP previews, raw copy or a renamed path suffix. */
extern uint8_t file_bytes[512];
extern const char *volume[2];
#define capacity(v) ((v)->rows*(v)->step)
#define program(kind) ((kind)>=EXE_TILE)
#define folder(v,n) ((n)!=NONE && ((v)->entries[n].flags & KOS_NS_ENTRY_CONTAINER))

/** Join a snapshot's path and named child, or clear out on overflow. */
void item_path(uint8_t id, uint8_t n, char *out);
/** Locate this visible grid cell's label left edge and icon band top. */
void icon_cell(uint8_t id, uint8_t n, int *x, int *y);
/** Consider the current exposed APP icons and attempt at most one. */
int preview_step(void);

/** Resolve mounted devices and build fixed tiles on blanked G6. */
int scene_init(void);
/** Rebuild only this slot's title, labels and optional status. */
int scene_tiles(uint8_t id, const char *message);
/** Reconstruct the desktop from state, preserving the bar. */
int scene_draw(void);
/** Move a visible front frame from old bounds and repair exposed pixels. */
int scene_move(const struct ui_rect *old);
/** Repaint one rectangle of the desktop, clipped to it, from all windows
 * in their present order. Reconsider the previews of damaged folders. */
int scene_damage(const struct ui_rect *r);
/** Forget the prepared title of a program's window after a change. */
void scene_title(uint8_t id);
/** Repaint a client through current occlusion. */
int scene_scroll(uint8_t id);
/** Draw the active thumb at its current preview position. */
int scene_thumb(void);
/** Select a visible index or NONE on the front view. */
int scene_select(uint8_t n);
/** Select the fixed two-colour arrow for this G6 session. */
int scene_pointer(void);
/** Replace the arrow with a wait pointer during synchronous repaint. */
int scene_busy(void);
#endif
