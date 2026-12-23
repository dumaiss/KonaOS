/** Permanent exit callbacks. Programs without output link only these slots. */
#include "kos_internal.h"

/** Installed when the console buffers output. Zero at program start. */
int (*kos_output_flush)(void);

/** Installed by foreground console admission. */
int (*kos_session_finish)(void);

/** Installed by fopen on first successful stream setup. Zero at startup. */
void (*kos_stream_flush)(void);

/**
 * Attempt pending terminal output before the open streams, even if the
 * first flush fails. Both callbacks run on the permanent application stack
 * and may overwrite low syscall scratch. The exit gate retains the status.
 */
void kos_exit_flush(void)
{
	if (kos_output_flush != (int (*)(void))0) {
		(void)kos_output_flush();
	}
	if (kos_stream_flush != (void (*)(void))0) {
		kos_stream_flush();
	}
	if (kos_session_finish) (void)kos_session_finish();
}
