/* A desktop without screen, keyboard or mouse: KView's own transport and an
 * echo. Status: 0 after "stop N" clients have left, else a step number. */
#include "kos.h"
#ifndef ZDESK_LINK
#include "../../../UserSoftware/KView/src/link.c"
uint8_t file_bytes[512];
#endif

uint16_t zdesk_rounds, zdesk_scans, zdesk_blocked; /* observed by the test */
uint8_t zdesk_left;

void link_closed(uint8_t n)
{
	(void)n;
	++zdesk_left;
}

/** One round over all clients. Return one if commands were left over
 * although their replies had room. */
static uint8_t round(void)
{
	struct kv_packet p;
	uint8_t n, i, more = 0;
	++zdesk_rounds;
	for (n = 0; n < KV_CLIENTS; ++n) {
		for (i = 0; i <= LINK_BATCH; ++i) {
			if (!client[n].used || !link_peek(n, &p)) break;
			if (i == LINK_BATCH) {
				more = 1;
				break;
			}
			if (!link_room(n, LINK_REPLY)) {
				++zdesk_blocked;
				break;
			}
			p.op = p.op == KV_PING && p.length <= KV_DATA_BYTES ? KV_PONG : KV_RESULT;
			link_send(n, &p);
			link_take(n);
		}
		link_finish(n);
	}
	return more;
}

int main(int argc, char **argv)
{
	uint8_t stop = argc > 1 ? argv[1][0] - '0' : 0, more = 0;
	int rc = link_open(512, 212);
	if (rc == -KOS_EEXIST) return 9;
	if (rc) return 1;
	while (!stop || zdesk_left != stop) {
		rc = kos_wait_any(0, KOS_EV_DEATH | KV_REG | KV_MAIL | KV_SPACE,
				  more ? KOS_POLL : KOS_FOREVER, 0);
		if (rc < 0) return 2;
		if (rc & KOS_EV_DEATH) link_reap();
		if (rc & KV_REG) {
			++zdesk_scans;
			link_register();
		}
		if (more || (rc & (KV_MAIL | KV_SPACE))) more = round();
	}
	return 0;
}
