/* Two programs share a page and wake each other only through reasons.
 * No console, timer or handler. "serve" publishes the page, a client opens
 * it. The first word of the client's tail is a letter: b sends a burst
 * through a ring that is much too small, i stays idle until it is killed,
 * w watches the registered client and ends once that client has ended,
 * n naps twice for a known time. */
#include "kos.h"
#include "kos/xmem.h"

#define MAIL 0x10u   /* to the server: commands were queued */
#define SPACE 0x20u  /* to the client: the ring drained */
#define RING 8u
#define COUNT 2000u

struct shared {
	struct kos_pid server, client;
	uint16_t head, tail;
	uint16_t ring[RING];
};
#define AT(field) __builtin_offsetof(struct shared, field)

static int page;
static uint8_t zero[256];

static uint16_t get(uint16_t at)
{
	uint16_t value = 0xffffu;
	(void)xread(page, at, &value, 2);
	return value;
}

static void put(uint16_t at, uint16_t value)
{
	(void)xwrite(page, at, &value, 2);
}

/** Drain completely before sleeping. Expect every value once, in order. */
static int serve(void)
{
	struct kos_pid self, client;
	uint16_t at, next = 0;
	int rc;
	page = xalloc(8192u, 0);
	if (page < 0) return 1;
	for (at = 0; at < 8192u; at += sizeof zero)
		if (xwrite(page, at, zero, sizeof zero) < 0) return 2;
	if (kos_self(&self) < 0 || xwrite(page, AT(server), &self, sizeof self) < 0 ||
	    xpublish("ZMAIL", page) < 0) return 3;
	while (next != COUNT) {
		uint16_t head;
		if (kos_wait_any(0, MAIL, KOS_FOREVER, 0) != MAIL) return 4;
		while ((head = get(AT(head))) != next) {
			while (next != head) {
				if (get(AT(ring) + (next % RING) * 2u) != next) return 5;
				++next;
			}
			put(AT(tail), next);
			if (xread(page, AT(client), &client, sizeof client) < 0) return 6;
			rc = kos_notify(&client, SPACE);
			/* The client may leave after its last message. */
			if (rc < 0 && rc != -KOS_ESTALE) return 7;
		}
	}
	return 0;
}

static int client(uint8_t idle)
{
	struct kos_pid self, server;
	uint16_t next;
	int rc;
	page = xopen("ZMAIL");
	if (page < 0) return 11;
	if (kos_self(&self) < 0 || xwrite(page, AT(client), &self, sizeof self) < 0 ||
	    xread(page, AT(server), &server, sizeof server) < 0) return 12;
	if (idle) return kos_wait_any(0, SPACE, KOS_FOREVER, 0);
	for (next = 0; next != COUNT; ++next) {
		while ((uint16_t)(next - get(AT(tail))) == RING)
			if (kos_wait_any(0, SPACE, KOS_FOREVER, 0) != SPACE) return 13;
		put(AT(ring) + (next % RING) * 2u, next);
		put(AT(head), next + 1u);
		rc = kos_notify(&server, MAIL);
		/* The server may read the last message and leave before this. */
		if (rc < 0 && (rc != -KOS_ESTALE || next != COUNT - 1u)) return 14;
	}
	return 0;
}

/** Started by the shell, like the client: they are not related. Register
 * nothing, but check once before sleeping on DEATH. */
static int watch(void)
{
	struct kos_pid other;
	uint8_t ends = 0;
	int rc;
	page = xopen("ZMAIL");
	if (page < 0) return 31;
	if (xread(page, AT(client), &other, sizeof other) < 0) return 32;
	while ((rc = kos_alive(&other)) == 1) {
		rc = kos_wait_any(0, KOS_EV_DEATH, 3000u, 0);
		if (rc != KOS_EV_DEATH) return 33;
		++ends;
	}
	return rc ? 34 : ends ? 0 : 35;
}

static int nap(void)
{
	if (kos_wait_any(0, 0, 100u, 0) != KOS_EV_TIMEOUT) return 41;
	return kos_wait_any(0, MAIL, 400u, 0) == KOS_EV_TIMEOUT ? 0 : 42;
}

int main(int argc, char **argv)
{
	if (argc < 1) return 20;
	if (argv[0][0] == 'w') return watch();
	if (argv[0][0] == 'n') return nap();
	return argv[0][0] == 's' ? serve() : client(argv[0][0] == 'i');
}
