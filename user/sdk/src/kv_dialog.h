/** What the dialogs share. */
#ifndef KV_DIALOG_H
#define KV_DIALOG_H
#include "kv_internal.h"

#define KV_D_RECORDS 8u
#define KV_D_BYTES 420u
/** Size of the contents, whose window is 8 wider and 15 higher. */
#define KV_D_FRAME_W 8u
#define KV_D_FRAME_H 15u
#define KV_D_EDGE 12
#define KV_D_BUTTON 64

/** Start a new set of widgets. */
void kv_d_begin(void);
/** Add one widget with a text or null. room is the greatest length of a text
 * that can change. Return its record, valid until the dialog opens, or null
 * if there is no more space. */
struct kv_widget *kv_d_add(uint8_t kind, uint8_t id, int x, int y, int w, int h,
			   const char *text, uint8_t room);
/** Buttons stand at the bottom right. place counts from the right. */
struct kv_widget *kv_d_button(uint8_t id, uint8_t place, const char *text);
/** Create, fill and show the window. width and height are those of the
 * contents. Return its number or a negative error. */
int kv_d_open(const char *title, uint16_t width, uint16_t height, uint8_t flags,
	      uint16_t *window);
/** Handle one event. Return the number of the button or KV_ACCEPT for a list
 * or field that was opened, KV_CANCEL for closing, else zero. */
int kv_d_event(uint16_t window, const struct kv_packet *e);
/** Wait for an answer. */
int kv_d_wait(uint16_t window);
/** The next alert offers Cancel first, because the other answer destroys
 * something. */
extern uint8_t kv_d_careful;
/** Called for NEED_ROWS of the dialog itself. */
extern void (*kv_d_rows)(const struct kv_packet *e);
#endif
