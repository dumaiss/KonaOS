/** Private state of one desktop connection. */
#ifndef KV_INTERNAL_H
#define KV_INTERNAL_H
#include "kos.h"
#include "kos/desktop.h"

#define KV_KEPT 8u

struct kv_state {
	struct kview view;
	struct kos_pid self;
	int page;
	uint8_t on, slot;
	uint8_t sent, taken;       /* own counts, never read back */
	uint8_t reasons;           /* the program's, met inside a call */
	uint8_t keys;              /* read by the program, for kv_line */
	uint8_t first, kept;       /* events saved while waiting for a reply */
	uint16_t request;
	struct kv_packet event[KV_KEPT];
};
extern struct kv_state kv;

/** Addresses while the page is mapped. Volatile keeps the order of writes. */
#define KV_AT(type, offset) ((volatile type *)((uint8_t *)kv.view.ptr + (offset)))
#define KV_SENT(n) KV_AT(struct kv_ring, KV_SLOT(n) + KV_COMMANDS)
#define KV_CAME(n) KV_AT(struct kv_ring, KV_SLOT(n) + KV_EVENTS)
#define KV_ROW() KV_AT(struct kv_row, KV_ROWS + sizeof(struct kv_row) * kv.self.slot)

/** Give everything back after the desktop has gone, or on leaving. */
void kv_drop(void);
/** Write one row request. The page is mapped. */
uint8_t kv_ask(uint8_t operation);
/** Read a matching answer: a result byte, or -KOS_EAGAIN. Page mapped. */
int kv_answer(uint8_t request);
/** Sleep for the desktop. Keep the program's reasons, detect the end of the
 * desktop or of this connection (-KOS_ESTALE, dropped). */
int kv_sleep(uint8_t mask, uint16_t ticks);
/** Move arrived events into the kept queue. When it is full look past the
 * rest. Copy the reply for request into reply and return one if it came. */
int kv_drain(uint16_t request, struct kv_packet *reply);
/** Put bytes into this client's part of the page. Return zero, KV_BAD or a
 * negative error. */
int kv_put(const void *from, uint16_t length);
/** Send a command about window id and return the desktop's status. */
int kv_command(struct kv_packet *packet, uint8_t op, uint8_t length, uint16_t id);
#endif
