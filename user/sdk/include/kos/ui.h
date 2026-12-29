/** Shared drawing primitives for a caller-owned 512×212 graphics session. */
#ifndef KOS_SDK_UI_H
#define KOS_SDK_UI_H

#include "kos/types.h"
#include "kos/key.h"
#include "kos/mouse.h"
#include "kos/errno.h"

#define UI_WIDTH 512
#define UI_HEIGHT 212
#define UI_BAR_HEIGHT 11
#define UI_BLACK 0
#define UI_DARK 1
#define UI_LIGHT 2
#define UI_WHITE 3
#define UI_OUTLINE 15

/** Caller-owned native pixel bounds. Right and bottom are exclusive. */
struct ui_rect {
    int left, top, right, bottom;
};

/**
 * Set indices 0..3 to the UI greys and 15 to black for sprite outlines.
 * Requires exclusive VIDEO and a freshly established 512×212 mode.
 * Keep foreground calls serialized. No palette rollback on failure.
 * @return Zero or a negative graphics error.
 */
int ui_palette(void);

/**
 * Intersect two half-open rectangles without subtracting unbounded edges.
 * @param[out] out Required result. May alias either input. When empty,
 * at least one upper edge is less than or equal to its lower edge.
 * @param[in] a First required rectangle.
 * @param[in] b Second required rectangle.
 * @return One if nonempty, zero if empty, -KOS_EINVAL on null input.
 */
int ui_intersect(struct ui_rect *out, const struct ui_rect *a,
                 const struct ui_rect *b);

/**
 * Fill the visible intersection with a UI shade in copy mode. Requires
 * a current exclusive 512×212 session and serialized foreground drawing.
 * @param[in] bounds Required rectangle with even horizontal edges.
 * @param[in] clip Required clip with even horizontal edges.
 * @param[in] shade Index 0..3.
 * @return Zero for submitted or empty work, -KOS_EINVAL for null, odd
 * or invalid shade arguments, or the graphics error. Follow libgfx's
 * batch and completion rules before relying on the finished pixels.
 */
int ui_fill(const struct ui_rect *bounds, const struct ui_rect *clip,
            uint8_t shade);

/** Reset the private graphical decoder and borrow a live keyboard_open
 * handle until the last poll. One serialized foreground reader per process.
 * Begin again after rebinding. No device drain or inherited route change. */
void ui_keys_begin(int handle);

/** Return one SDK key, zero if incomplete/empty or a negative input error.
 * Requires ui_keys_begin. Reads replay first, then up to nine fresh bytes
 * plus a final Escape lookahead. Same partial CSI and rejection rules as
 * key_pending, including possible loss of Escape on lookahead error. */
int ui_key_poll(void);

/** Suspend after an empty poll on the borrowed ui_keys_begin channel.
 * Pass nonzero for the selected mouse as well, zero for keyboard alone.
 * Poll again on zero and propagate negative errors as for kos_input_wait. */
int ui_key_wait(uint8_t pointer);

/** One caller-owned sample. Keyboard-only clients zero the other fields.
 * pressed includes collapsed clicks, released includes their up edge.
 * Coordinates retain single-pixel precision. Wheel is the signed delta. */
struct ui_event {
    int key, x, y, wheel;
    uint8_t moved, present, buttons, pressed, released;
};

#define UI_EDIT_IDLE     0
#define UI_EDIT_CHANGED  1
#define UI_EDIT_ACCEPT   2
#define UI_EDIT_CANCEL   3

/**
 * Edit the end of a caller-owned draft. No retained state or drawing.
 * @param[in,out] text Required NUL-terminated draft with limit+1 writable
 * bytes in the caller's current mapping. Discard it on cancellation.
 * @param[in] limit Maximum bytes excluding NUL, 1..254.
 * @param[in] key One decoded key. Bytes 32..255 except DEL append.
 * Backspace, DEL and KEY_DELETE shorten. CR accepts and Escape cancels.
 * @return UI_EDIT_CHANGED, UI_EDIT_ACCEPT, UI_EDIT_CANCEL or UI_EDIT_IDLE.
 * An append at capacity returns -KOS_ENOSPC without mutation. Invalid
 * bounds, NULL or a missing NUL within capacity give -KOS_EINVAL.
 */
int ui_edit_key(char *text, uint8_t limit, int key);

/** Immutable borrowed row. Null text is a separator with command zero.
 * Text labels fit the pane with eight pixels of padding at either end.
 * Commands use IDs 1..255. Set disabled before opening the menu. */
struct ui_item {
    const char *text;
    uint8_t command, disabled;
};

/** Bar heading and popup in native pixels. A null title draws the cup
 * at x=4 with span 36. Other spans are 6 * title length + 12. Provide
 * even, disjoint spans within the bar and even width 20..512. Supply
 * count rows totaling at most 199 lines (10 per command, 5 per rule). */
struct ui_heading {
    const char *title;
    const struct ui_item *items;
    int x, span, width;
    uint8_t count;
};

/** Caller-owned, initially zero. Retain descriptors, strings, enablement
 * and covered pixels unchanged until close. Inspect open for capture and
 * context for the retained originating descriptor. After external capture,
 * set suppress nonzero to swallow pointer input through a present all-up
 * sample. Other fields are private. Use the same instance for dialog
 * capture. No overlapping trackers. */
struct ui_menu {
    const struct ui_heading *bar, *open, *context;
    int x, y, height, row_y;
    uint8_t count, index, row, held, suppress, lit;
};

#define UI_PASS 0
#define UI_CONSUMED 256

/** Draw count (1..254) headings and initialize a closed menu. Requires
 * exclusive G6 page zero, UI palette, no batch or upload. Foreground only.
 * Return zero or negative graphics error. Reinitialize after lease loss. */
int ui_bar(struct ui_menu *m, const struct ui_heading *bar, uint8_t count);

/** Route one complete event. Return UI_PASS for the application,
 * UI_CONSUMED for capture or cancellation, 1..255 for a command after
 * restoration, or a negative graphics error (abandon the session).
 * Pass an optional context heading for the current hit. Keep its original
 * target until delivery. While tracking, reserve lines starting at 256
 * for the tallest reachable popup (2 plus the sum of row heights).
 * Escape then keyboard navigation take precedence over pointer action.
 * Right wins simultaneous idle presses. Opposing presses during tracking
 * cancel. Suppress held buttons through a present release after a transition
 * or loss of presence. Never redispatch a consumed event or command.
 * Requires the ui_bar session and nonnull state and sample. */
int ui_menu_event(struct ui_menu *m, const struct ui_event *event,
                  const struct ui_heading *context);

/** Sample both devices once. Borrow an initialized 512×212 mouse with
 * exclusive tracking and a writable event. Call ui_keys_begin first.
 * Return 1 for a new sample, 0 if unchanged (event untouched), or a
 * negative input error. Transfers and clears accumulated wheel and edges.
 * Read the mouse first. On error do not dispatch the event. A keyboard
 * error can follow a consumed mouse report and updated tracker. Abandon
 * the session on input errors, which need not be safe to retry. */
int ui_poll(struct mouse *m, struct ui_event *e);

/** Same ownership and result as ui_poll. Suspend between empty polls on
 * keyboard and mouse readiness as for kos_wait_pointer. Return on an event or error. Requires
 * enabled IRQs, a live timer and foreground context. */
int ui_wait(struct mouse *m, struct ui_event *e);

/** Confine one event to a modal default button after menu closure.
 * Supply the same tracker, a complete sample and a visible half-open
 * even-edged button face in UI greys. Returns 1 for Enter, Escape or
 * release of an armed button inside, 0 to continue or a graphics error.
 * On dismissal restore the complete dialog before further dispatch.
 * Uses ui_menu_event's capture and presence rules. */
int ui_dialog_event(struct ui_menu *m, const struct ui_event *event,
                    const struct ui_rect *face);

#define UI_CONFIRM_ACCEPT 1
#define UI_CONFIRM_CANCEL 2

/** Route one complete event after menu closure. Escape or a fresh right
 * press cancels before affirmation. The named affirmative key (zero
 * disables it), or an armed left press then release within the button
 * face, accepts. Loss of presence disarms the mouse. A suppressed pointer
 * contributes no edges through the first present all-up sample, independently
 * of keyboard input. Supply the same tracker and face as ui_dialog_event.
 * Return UI_CONFIRM_ACCEPT, UI_CONFIRM_CANCEL, 0 to continue, or a negative
 * graphics error. The caller owns and restores the modal's saved pixels. */
int ui_confirm_event(struct ui_menu *m, const struct ui_event *event,
                     const struct ui_rect *face, int affirmative);

/** Paint progress inside a nonnull, nonempty, fully visible half-open G6
 * page-zero rectangle with even horizontal edges. Complete must be an even
 * pixel width from zero through the rectangle width. Repaint the nonempty
 * completed span dark and the nonempty remainder white. Return zero or the
 * first graphics error. The foreground caller owns the frame, scale,
 * display lease, update timing and cancellation. */
int ui_progress(const struct ui_rect *interior, int complete);

/** Up to UI_WINDOWS caller-owned slots, identified by index. Start with
 * zeroed storage. While open, bounds are the current half-open frame, saved
 * is the exact normal frame. order[0..count-1] holds open slot indices from
 * back to front; front is order[count-1] when count > 0. Inspect tracking to
 * route title capture and clear clicked on an intervening action. Other drag
 * and click fields are private. */
#define UI_WINDOWS 4
struct ui_window {
    struct ui_rect bounds, saved;
    uint8_t open, full;
};
struct ui_windows {
    struct ui_window slot[UI_WINDOWS];
    uint8_t order[UI_WINDOWS];
    uint8_t count, front, tracking, outline, clicked;
    int x, y;
    struct ui_rect pending;
    uint32_t when;
};

#define UI_DESKTOP UI_WINDOWS
#define UI_TITLE 1
#define UI_CLOSE 2
#define UI_FULL 3
#define UI_CONTENT 4
#define UI_UP 5
#define UI_DOWN 6
#define UI_MOVED 7
#define UI_TRACK 8

/** Initialize or reopen a closed slot (0 or 1) and bring it forward.
 * Supply an even-edged frame at least 80×32 inside the desktop below
 * the bar. Keep all geometry and depth changes outside title capture.
 * Window operations change state only unless documented otherwise. */
void ui_window_open(struct ui_windows *d, uint8_t id, const struct ui_rect *frame);
/** Close the front slot or send it behind the other open slot when
 * close is zero. Requires a front window and no capture. */
void ui_window_back(struct ui_windows *d, uint8_t close);
/** Activate an open slot outside capture. Redraw changed decorations
 * and exposed areas before handling the next event. */
void ui_window_focus(struct ui_windows *d, uint8_t id);
/** Toggle the front slot between its normal frame and the whole desktop.
 * A full window stays fixed until restored. Requires no capture. */
void ui_window_full(struct ui_windows *d);
/** Return the visible slot under a native hotspot, else UI_DESKTOP. */
uint8_t ui_target(const struct ui_windows *d, int x, int y);
/** Classify a point inside the slot. Returns UI_TITLE, UI_CLOSE, UI_FULL,
 * UI_CONTENT, UI_UP, UI_DOWN, UI_TRACK or zero for inert chrome. Hide controls for
 * inactive windows. Body is inset 2 left, 12 top, 18 right and 1 bottom. */
uint8_t ui_part(const struct ui_window *w, uint8_t active, int x, int y);
/** Subtract cover from damage. Supply four output rectangles disjoint
 * from the inputs. Returns 0..4 disjoint, nonempty half-open fragments.
 * Both inputs must be nonempty. */
uint8_t ui_exposed(struct ui_rect *out, const struct ui_rect *damage,
                   const struct ui_rect *cover);
/** Copy a tile through an even-edged visible clip. dst must be an
 * even-edged on-screen rectangle and the equally sized source at sx,sy
 * must fit VRAM. Foreground G6 session. Returns zero or graphics error. */
int ui_tile(const struct ui_rect *dst, const struct ui_rect *clip, int sx, int sy);
/** Vertical track in native screen lines, excluding the two eight-line
 * arrows. The application reads start for the track origin, top and size
 * for drawing, offset for the committed row and tracking for capture.
 * Other fields are private.
 * Keep stable from press through release. No drawing or device ownership. */
struct ui_scroll {
    uint8_t top, size, offset, tracking;
    uint8_t start, travel, limit, grab, origin;
};

/** Initialize a caller-owned track entirely on screen, length 5..212,
 * visible 1..255 and offset 0..max(total-visible,0). Empty and all-visible
 * views fill the track and cannot drag. Do not reinitialize in capture. */
void ui_scroll_set(struct ui_scroll *s, uint8_t start, uint8_t length,
                   uint8_t visible, uint8_t total, uint8_t offset);
/** Feed a left press inside UI_TRACK then every captured sample. Returns
 * a signed page direction (-1 or +1) for an outside-thumb press, else zero.
 * Preview top while tracking, commit offset on release at the latest y.
 * Escape, opposing button or absent pointer restores the original thumb.
 * Consume each sample and suppress held input through present all-up. */
int ui_scroll_event(struct ui_scroll *s, const struct ui_event *e);

/** Feed an active title left press, then every sample while tracking.
 * Supply timer_now counts on the initial press. Clear clicked after any
 * intervening action. Freeze the G6 grey scene until tracking clears.
 * Escape, loss of presence and right press cancel. Suppress held input
 * after cancellation until a present all-up sample. Returns zero, UI_FULL
 * for a double-click request, UI_MOVED after committing bounds (copy or
 * redraw the front and repair old-minus-new), or a negative drawing error.
 * Foreground only, no competing menu, batch or upload. Abort on error. */
int ui_title_event(struct ui_windows *d, const struct ui_event *e, uint32_t now);

#endif
