/** Permanent exit target. Only synchronous foreground code enters the
 * presentation overlay. */
#include "con_internal.h"
#include "../con/terminal.h"

uint8_t con_lost;
/** Permanent across terminal remaps. Zero disarmed, one requested, two
 * delivered. A failed send cancels before a caller can ignore its result. */
uint8_t con_pause;

/** Drop private rights after flushes and disarm the one-shot callback. */
static int finish(void)
{
    int rc;
    kos_session_finish = 0;
    rc = con_finish();
    if (con_serial) {
        if (unbind(con_serial) < 0) rc = -KOS_EIO;
        con_serial = 0;
    }
    return rc;
}

/** Install the permanent exit target only after complete admission. */
int console_start(void)
{
    int rc;
    if (con_lost) return -KOS_EIO;
    if (kos_session_finish) return 0;
    rc = con_start();
    if (rc >= 0) kos_session_finish = finish;
    return rc;
}

/** Always release custody, even on a flush error. */
int console_close(void)
{
    int rc = console_flush();
    int closed = finish();
    return rc < 0 ? rc : closed;
}
