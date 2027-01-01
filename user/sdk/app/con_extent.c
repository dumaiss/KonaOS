/** Independent optional console continuation for a bounded image. */
#include "../src/con_internal.h"
#include "../con/terminal.h"

/**
 * Retain the console's three custody phases while calling the bounded SDK
 * entry. A refused child keeps the decoder. A completed child publishes all
 * status bits before custody recovery can use any shared syscall state.
 */
int console_run_extent(const char *path, const char *args, uint32_t base,
		       uint32_t length, int *status)
{
	struct kos_invitation id;
	uint16_t child;
	uint8_t away;
	int rc, result;

	if (!CON_RANGE(status, sizeof *status)) return -KOS_EINVAL;
	rc = console_flush();
	if (rc < 0) return rc;
	rc = console_start();
	if (rc < 0) return rc;
	rc = con_away(path, base);
	if (rc < 0) return rc;
	away = rc;
	rc = con_offer(&id);
	if (rc < 0) return away ? con_back(rc, 0) : rc;

	result = kos_exec_extent(path, args, base, length, &child, &id, 0);
	if (!result) *status = (int)child;
	rc = con_resume(result == 0);
	if (away) rc = con_back(rc, result == 0);
	if (rc < 0) {
		(void)console_close();
		return result ? rc : CONSOLE_LOST;
	}
	return result ? result : rc;
}
