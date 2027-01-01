/* Clients of the stand-in desktop. The first letter of the tail selects:
 * p  1000 PINGs through the library, then leave
 * r  1000 PINGs through a full command ring, written by hand
 * i  connect and sleep: 0 never, 60 when the desktop has gone
 * f  the connection must be refused, status 0
 * q  connect, leave, and connect again, twenty times
 * b  break the command count: status 61 when the desktop refuses */
#include "kos.h"
#include "../../../user/sdk/src/kv_internal.h"
#include "zones.h"

#define COUNT 1000u

static int pings(void)
{
	struct kv_packet p;
	uint16_t i;
	for (i = 0; i != COUNT; ++i) {
		p.op = KV_PING;
		p.length = 2;
		p.data.w[0] = i;
		if (kv_call(&p)) return 10;
		if (p.op != KV_PONG || p.data.w[0] != i) return 11;
	}
	p.length = 13;
	return kv_call(&p) == -KOS_EINVAL ? 0 : 12;
}

/** Fill four command and eight reply places before reading anything. Both
 * sides then have to block and wake each other. */
static int ring(void)
{
	volatile struct kv_ring *out, *in;
	uint16_t sent = 0, got = 0;
	uint8_t blocked, bits;
	int rc;
	while (got != COUNT) {
		blocked = 0;
		if (vopen(&kv.view)) return 20;
		out = KV_SENT(kv.slot);
		in = KV_CAME(kv.slot);
		bits = 0;
		while (sent != COUNT) {
			volatile struct kv_packet *p;
			if ((uint8_t)(kv.sent - out->read_count) == KV_COMMAND_PLACES) {
				out->want_space = 1;
				if ((uint8_t)(kv.sent - out->read_count) == KV_COMMAND_PLACES) {
					blocked = 1;
					break;
				}
			}
			out->want_space = 0;
			p = (volatile struct kv_packet *)(out + 1) + (kv.sent & 3u);
			p->op = KV_PING;
			p->length = 2;
			p->request = sent + 1u;
			p->data.w[0] = sent++;
			out->write_count = ++kv.sent;
			bits = KV_MAIL;
		}
		/* Read replies only once nothing more can be sent. */
		if (!bits) {
			while (kv.taken != in->write_count) {
				volatile struct kv_packet *p =
					(volatile struct kv_packet *)(in + 1) + (kv.taken & 7u);
				if (p->op != KV_PONG || p->data.w[0] != got ||
				    p->request != got + 1u) return 21;
				++got;
				++kv.taken;
				blocked = 0;
			}
			in->read_count = kv.taken;
			if (in->want_space) bits |= KV_SPACE;
		}
		/* A desktop that waits for our reading does not notify again.
		 * Nap before reading, so that all eight reply places fill. */
		if (bits && kv.taken != in->write_count) {
			if (vclose(&kv.view)) return 22;
			if (kos_notify(&kv_desktop.desktop, bits)) return 23;
			(void)kos_wait_any(0, 0, 12u, 0);
			continue;
		}
		if (vclose(&kv.view)) return 22;
		if (bits) {
			rc = kos_notify(&kv_desktop.desktop, bits);
			if (rc) return 23;
		}
		if (got == COUNT) break;
		if (blocked || sent == COUNT) {
			rc = kos_wait_any(0, KV_MAIL | KV_SPACE | KOS_EV_DEATH, 3000u, 0);
			if (rc < 0 || (rc & KOS_EV_TIMEOUT)) return 24;
		}
	}
	return 0;
}

static int again(void)
{
	uint8_t i;
	for (i = 0; i != 20u; ++i) {
		kv_disconnect();
		if (kv_event((struct kv_packet *)0) != -KOS_ENODEV) return 40;
		if (kv_connect(ZONE_PAGE)) return 41;
	}
	return 0;
}

int main(int argc, char **argv)
{
	char mode = argc ? argv[0][0] : 0;
	int rc = kv_connect(ZONE_PAGE);
	if (mode == 'f') return rc == -KOS_ENOSPC ? 0 : 30;
	if (rc) return 31;
	if (kv_connect(ZONE_PAGE) != -KOS_EBUSY) return 32;
	if (mode == 'q') rc = again();
	else if (mode == 'r') rc = ring();
	else if (mode == 'p') rc = pings();
	else {
		if (mode == 'b') {
			if (vopen(&kv.view)) return 33;
			KV_SENT(kv.slot)->write_count = 9;
			(void)vclose(&kv.view);
			(void)kos_notify(&kv_desktop.desktop, KV_MAIL);
		}
		rc = kv_wait(0, KOS_FOREVER);
		if (rc != -KOS_ESTALE) return 34;
		return kos_alive(&kv_desktop.desktop) == 1 ? 61 : 60;
	}
	if (!rc) kv_disconnect();
	return rc;
}
