/** Synchronous test stages require their parent presentation back intact.
 * Each expects a small nonnegative status. Fail closed if handoff failed
 * and never execute a completed stage twice. */
#ifndef KOS_TEST_FOREGROUND_H
#define KOS_TEST_FOREGROUND_H

#include "kos.h"

static int foreground(const char *path, const char *tail)
{
	int status;
	int rc = console_run(path, tail, &status);

	if (rc < 0) return rc;
	if (rc == CONSOLE_LOST) exit(1);
	if (rc == CONSOLE_RESTART &&
	    (console_close() < 0 || console_start() < 0)) exit(1);
	return status;
}

#endif
