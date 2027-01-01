#include "kos.h"
#include "kos_internal.h"

/** Borrow the existing SDK pause marker, whose lifetime is permanent. */
extern const struct kos_invitation kos_pause_tag;

/**
 * Implementation walkthrough:
 * 1. Clear prior OUT data and verify local inputs before staging anything.
 * 2. Stage the carrier and point START at the borrowed extent. The ordinary
 *    START and WAIT gate preserves caller mapping and records completion.
 * 3. Retire OUT on refusal and completion. Publish the full status only when
 *    the gate records a completed launch.
 */
int kos_exec_extent(const char *path, const char *args, uint32_t base,
		    uint32_t length, uint16_t *status,
		    const struct kos_invitation *invitation, uint8_t flags)
{
	uint16_t path_length, args_length;
	struct kos_start_extent extent;
	int result;

	kos_exec_ran = 0u;
	memset((void *)KOS_EXEC_OUT, 0, KOS_EXEC_BYTES);
	if (invitation && invitation->version == 0u) invitation = 0;
	if (!status || flags > KOS_EXEC_PAUSE || (flags && invitation)) return -KOS_EINVAL;
	path_length = kos_launch_length(path, KOS_PATH_MAX - 1u);
	args_length = kos_launch_length(args, KOS_STARTUP_TAIL_MAX);
	if (!path_length || path_length == 0xFFFFu || args_length == 0xFFFFu) return -KOS_EINVAL;

	if (flags) invitation = &kos_pause_tag;
	if (invitation) *(struct kos_invitation *)KOS_EXEC_OUT = *invitation;
	kos_scratch.start.exec.path = (uint16_t)path;
	kos_scratch.start.exec.length = path_length;
	kos_scratch.start.exec.args = (uint16_t)args;
	kos_scratch.start.exec.args_length = args_length;
	extent.base = base;
	extent.length = length;
	kos_scratch.start.extent = (uint16_t)&extent;
	kos_scratch.start.flags = KOS_START_EXTENT | KOS_START_FOREGROUND | kos_next_launch;
	kos_next_launch = 0;
	result = kos_exec_gate();

	memset((void *)KOS_EXEC_OUT, 0, KOS_EXEC_BYTES);
	if (!kos_exec_ran) return result;
	*status = (uint16_t)result;
	return 0;
}
