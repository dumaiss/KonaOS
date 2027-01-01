/** Interactive launch always runs in the caller map. No presentation
 * activation remains live while EXEC borrows path, tail or status. */
#include "con_internal.h"
#include "../con/terminal.h"

/**
 * Flush then yield before staging the independent invitation. Return to the
 * caller's map for the actual EXEC. Save launch success separately from its
 * payload before allowing any cleanup to reuse syscall scratch.
 */
int console_run(const char *path, const char *args, int *status)
{
    /* Foreground EXEC is synchronous and cannot run in callbacks. Only
     * con_offer success writes this private permanent record. The launch
     * gate copies its value and never retains this address. */
    static struct kos_invitation id;
    int rc, result;
    uint8_t ran, away;
    /* Phase 1. Do not suspend a client with a failed output prefix. */
    if (!CON_RANGE(status, sizeof *status)) return -KOS_EINVAL;
    rc = console_flush();
    if (rc < 0) return rc;
    rc = console_start();
    if (rc < 0) return rc;
    rc = con_away(path, 0);
    if (rc < 0) return rc;
    away = rc;
    rc = con_offer(&id);
    if (rc < 0) return away ? con_back(rc, 0) : rc;
    /* Phase 2. EXEC borrows only the restored caller's visible pointers. */
    result = kos_exec_launch(path, args, &id);
    memset(&id, 0, sizeof id);
    ran = kos_exec_ran;
    if (ran) *status = result;
    /* Phase 3. Failure without a child leaves the private decoder intact. */
    rc = con_resume(ran);
    if (away) rc = con_back(rc, ran);
    if (rc < 0) {
        (void)console_close();
        return ran ? CONSOLE_LOST : rc;
    }
    return ran ? rc : result;
}
