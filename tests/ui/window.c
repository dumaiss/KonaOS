/* A program with windows, driven by the test through its variables. The test
 * sets a[], text and then go. The program performs one call, stores the
 * result and clears go. It records every event unless mute is set. */
#include "kos.h"
#include "kos/desktop.h"
#include "kos/clip.h"
#include "zones.h"

volatile uint8_t go, mute;
/* Without a desktop: 0 end at once, else work so many ticks first. */
uint16_t late;
uint16_t a[8], value;
char text[80];
int status;
uint8_t events;
struct kv_packet log[32];

static void perform(void)
{
	static struct kv_packet p;
	switch (go) {
	case 'c': status = kv_create_flags(a[0], a[1], a[2], a[3], a[4], 0); break;
	case 't': status = kv_title(a[0], text); break;
	case 's': status = kv_show(a[0]); break;
	case 'x': status = kv_close(a[0]); break;
	case 'd': kv_disconnect(); status = 0; break;
	case 'h': for (;;) ++value; /* hangs, and go stays */
	case 'j': kv_disconnect(); ((void (*)(void))0x9000u)(); break; /* into the closed zone */
	case 'z': (void)kos_wait_any(0, KOS_EV_CHILD, KOS_FOREVER, 0); break;
	case 'k': status = kv_connect(ZONE_PAGE); break;
	case 'w': status = clip_write(a[0], text, a[1]); break;
	case 'g': status = clip_read(a[0], text, a[1]); break;
	case 'l': status = clip_length(); break;
	case 'r': /* a raw packet: op, length, then up to six words */
		p.op = (uint8_t)a[0];
		p.length = (uint8_t)a[1];
		memcpy(&p.data, a + 2, sizeof p.data);
		status = kv_call(&p);
		value = p.data.w[2];
		if (!status) status = p.op == KV_RESULT ? p.data.b[3] : 0x100 | p.op;
		break;
	}
	go = 0;
}

int main(void)
{
	int rc = kv_connect(ZONE_PAGE);
	if (rc) return rc == -KOS_EHELD ? KV_RESTART : 1;
	for (;;) {
		if (go == 'q') return 0;
		if (go) perform();
		if (mute) rc = kos_wait_any(0, 0, 3u, 0);
		else {
			rc = kv_wait(0, 3u);
			if (rc == -KOS_ESTALE) {
				struct kos_pid id;
				if (!late) return 2;
				status = kos_start("/system/files.exe", "", KOS_START_BACKGROUND, 0, 0, &id);
				(void)kos_wait_any(0, 0, late, 0);
				if (a[7] == 99u) {
					value = clip_length();
					(void)kos_wait_any(0, 0, late, 0);
				}
				return 2;
			}
			while (kv_event(log + (events & 31u)) == 1) ++events;
		}
	}
}
