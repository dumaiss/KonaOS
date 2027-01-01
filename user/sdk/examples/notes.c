/** Two windows on the KView desktop: "Notes" and "Tools".
 *
 * Start it from KView. Drag the windows, close them. Notes asks twice: the
 * first click on its close box only changes the title, as a program with
 * unsaved work would do. The program ends with its last window. */
#include "kos/desktop.h"
#include "zones.h"

#define NOTES 1u
#define TOOLS 2u

int main(void)
{
	struct kv_packet e;
	uint8_t warned = 0, windows = 2;
	int rc = kv_connect(ZONE_PAGE);

	/* KView waits for this program and cannot answer. It starts it again
	 * beside itself when it sees this status. */
	if (rc == -KOS_EHELD) return KV_RESTART;
	if (rc) return 1;
	/* Two small windows of fixed size. Most programs use kv_create. */
	if (kv_create_flags(NOTES, 60, 40, 240, 100, 0) || kv_title(NOTES, "Notes") ||
	    kv_show(NOTES) || kv_create_flags(TOOLS, 320, 90, 120, 80, 0) ||
	    kv_title(TOOLS, "Tools") || kv_show(TOOLS))
		return 2;
	while ((rc = kv_wait(0, KOS_FOREVER)) > 0) {
		while (kv_event(&e) > 0) {
			if (e.op != KV_CLOSE_REQUEST) continue;
			if (e.data.w[0] == NOTES && !warned) {
				warned = 1;
				(void)kv_title(NOTES, "Notes - close again to discard");
				continue;
			}
			(void)kv_close(e.data.w[0]);
			if (!--windows) return 0;
		}
	}
	/* The desktop has gone. A real program saves its work here. */
	return rc == -KOS_ESTALE ? 0 : 3;
}
