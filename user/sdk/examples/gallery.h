/** What the three windows of the Widget Gallery share. */
#ifndef GALLERY_H
#define GALLERY_H
#include "kos.h"
#include "kos/desktop.h"

#define WINDOW 1u
#define CONTROLS 2u
#define EDITOR 3u
#define SHOWN (KV_VISIBLE | KV_ENABLED)

/** A record and its text, or its texts one after the other. The program turns
 * these into one block. */
struct item {
	struct kv_widget w;
	const char *text;
};

/* gallery.c */
extern uint8_t block[KV_BLOCK_BYTES];
int build(uint16_t window, const struct item *items, uint8_t count);
char *number(char *to, uint16_t value, uint8_t digits);

/* controls.c */
void controls_open(void);
void controls_event(const struct kv_packet *e);

/* editor.c */
void editor_open(void);
void editor_event(const struct kv_packet *e);
#endif
