/** The desktop's end of the connections. No drawing and no KView state, so
 * the stand-in desktop of the tests runs the same code. */
#ifndef KVIEW_LINK_H
#define KVIEW_LINK_H
#include "kos.h"
#include "kos/desktop.h"

#define LINK_BATCH 4u           /* commands of one client in one round */
#define LINK_REPLY KV_EVENT_PLACES
#define LINK_EVENT (KV_EVENT_PLACES-1u) /* the last place is for a reply */

/** The only trusted record of who owns a slot and how far both rings are. */
struct link_client {
    struct kos_pid id;
    uint8_t used, sent, taken, want, bits;
};
extern struct link_client client[KV_CLIENTS];
extern int link_page;

/** Create and publish the page. Return zero or a negative error, which
 * includes -KOS_EEXIST beside another desktop. */
int link_open(uint16_t width, uint16_t height);
/** Say whether another program has the screen, so that nobody waits for an
 * answer that the desktop cannot give. */
void link_away(uint8_t away);
/** Drop clients that have ended. */
void link_reap(void);
/** Answer every open registration request. */
void link_register(void);
/** Look at the next command without taking it. Return one or zero. */
uint8_t link_peek(uint8_t n, struct kv_packet *packet);
/** Take the command that link_peek returned. */
void link_take(uint8_t n);
/** Return one if fewer than limit places are used. Otherwise ask for
 * KV_SPACE and return zero. */
uint8_t link_room(uint8_t n, uint8_t limit);
/** Add one packet. Call link_room first. */
void link_send(uint8_t n, const struct kv_packet *packet);
/** Publish the read count and wake the client once for everything. */
void link_finish(uint8_t n);

/** Supplied by the owner of the windows, before a slot becomes free. */
void link_closed(uint8_t n);
/** At least 384 permanent bytes, free between calls. */
extern uint8_t file_bytes[512];
#endif
