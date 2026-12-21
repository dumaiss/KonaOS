#ifndef KVIEW_SCENE_H
#define KVIEW_SCENE_H
#include "kos.h"
#include "kos/ui.h"

#define ITEMS 32
#define NONE 255
/** A row index is valid only within this immutable listing. The extra
 * record detects overflow. Directory state is never shared between slots. */
struct view {
    uint8_t icons, first, selected, saved_first, count, rows, step;
    char path[KOS_PATH_MAX];
    struct kos_ns_entry entries[ITEMS+1];
};
extern struct ui_windows desk;
extern struct view view[2];
extern struct ui_scroll thumb;
/** Relative row before position changes, consumed by synchronous scroll. */
extern uint8_t prior_row;
extern const char *volume[2];
#define capacity(v) ((v)->rows*(v)->step)
#define folder(v,n) ((n)!=NONE && ((v)->entries[n].flags & KOS_NS_ENTRY_CONTAINER))

/** Resolve mounted devices and build fixed tiles on blanked G6. */
int scene_init(void);
/** Rebuild only this slot's title, labels and optional status. */
int scene_tiles(uint8_t id, const char *message);
/** Reconstruct the desktop from state, preserving the bar. */
int scene_draw(void);
/** Move a visible front frame from old bounds and repair exposed pixels. */
int scene_move(const struct ui_rect *old);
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
