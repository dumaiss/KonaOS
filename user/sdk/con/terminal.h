/** Private synchronous terminal and graphics interface. */
#ifndef KOS_TERMINAL_H
#define KOS_TERMINAL_H
#include "kos.h"
#include "kos/console_render.h"
#include "../src/con_internal.h"

#define TERM_COLUMNS 85u
#define TERM_ROWS con_rows
#define TERM_SCROLL_BOTTOM (TERM_ROWS - 1u)
#define TERM_NORMAL 0u
#define TERM_ESC 1u
#define TERM_CSI 2u
#define TERM_ESC_HASH 3u
#define TERM_CHARSET 4u

/** Complete scalar state between foreground calls. No borrowed addresses. */
struct terminal {
    uint8_t term_state, esc_count, csi_private, csi_param_count;
    uint8_t csi_accum, csi_param0, csi_param1;
    uint8_t text_col, text_row, cursor_visible, current_attr;
    uint8_t saved_col, saved_row, saved_attr, auto_wrap;
};
extern struct terminal term;
extern uint8_t screen_origin;
void screen_resume(void);
void screen_suspend(void);
int screen_pointer(int x, int y);
void screen_row(uint16_t x, uint8_t y, const uint8_t *data, uint8_t n);
int con_start(void);
int con_finish(void);
int con_offer(struct kos_invitation *inv);
int con_resume(uint8_t ran);
/** Keep the final display until the keys that end a pause. */
void con_hold(uint8_t input);
int con_drop(void);
/** Go on with an empty screen on the display that is there now, or with the
 * text from before, which kept belongs to. */
int con_fresh(const struct terminal *kept);
/** The cursor has moved since the screen was empty. */
uint8_t con_shown(void);
/** Before con_offer: get the whole display if the program at path, or the one
 * at base in a container, does not run below the bar. Return one if so. */
int con_away(const char *path, uint32_t base);
/** After con_resume: give it back. rc is the result of con_resume. */
int con_back(int rc, uint8_t ran);
void term_set_defaults(void);
void term_write(const uint8_t *bytes, uint16_t length);
void term_records(const uint8_t *bytes, uint16_t length);
void screen_init(void);
/** Get ready to draw below the bar with the ports that KView has published.
 * Hold the lock. screen_unshare forgets them. */
void screen_share(void);
void screen_unshare(void);
void screen_sync(void);
void screen_clear(void);
void screen_copy_rows(uint8_t src, uint8_t dst, uint8_t count, uint8_t bottom_up);
void screen_fill_cells(uint8_t col, uint8_t row, uint8_t width, uint8_t height);
void screen_text(const uint8_t *bytes, uint8_t length);
void screen_invert(uint8_t col, uint8_t row, uint8_t width);
void screen_scroll(uint8_t top, uint8_t height, uint8_t direction, uint8_t attr);
int con_send(const uint8_t *bytes, uint16_t length);
#endif
