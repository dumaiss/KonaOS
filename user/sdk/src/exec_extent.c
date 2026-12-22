#include "kos.h"
#include "kos_internal.h"

/** Borrow the existing SDK pause marker, whose lifetime is permanent. */
extern const struct kos_invitation kos_pause_tag;

/** Make the staged bounded crossing and preserve its carry discriminator. */
int kos_exec_extent_gate(void);

/** Return the length of a borrowed string, or FFFFh when it exceeds limit. */
static uint16_t extent_string_length(const char *text, uint8_t limit)
{
	uint8_t length = 0u;

	if (text == 0) return 0u;
	while (text[length] != '\0') {
		if (length == limit) return 0xFFFFu;
		++length;
	}
	return length;
}

/**
 * Implementation walkthrough:
 * 1. Clear prior OUT data and verify local inputs before staging anything.
 * 2. Stage the chosen single carrier and the fixed-size request. The bounded
 *    gate restores caller mapping and separately records whether the child ran.
 * 3. Retire OUT on refusal and completion. Publish the full status only when
 *    the gate records a completed launch.
 */
int kos_exec_extent(const char *path, const char *args, uint32_t base,
		    uint32_t length, uint16_t *status,
		    const struct kos_invitation *invitation, uint8_t flags)
{
	uint16_t path_length, args_length;
	int result;

	kos_exec_ran = 0u;
	memset((void *)KOS_EXEC_OUT, 0, KOS_EXEC_BYTES);
	if (invitation && invitation->version == 0u) invitation = 0;
	if (!status || flags > KOS_EXEC_PAUSE || (flags && invitation)) return -KOS_EINVAL;
	path_length = extent_string_length(path, KOS_PATH_MAX - 1u);
	args_length = extent_string_length(args, KOS_STARTUP_TAIL_MAX);
	if (!path_length || path_length == 0xFFFFu || args_length == 0xFFFFu) return -KOS_EINVAL;

	if (flags) invitation = &kos_pause_tag;
	if (invitation) *(struct kos_invitation *)KOS_EXEC_OUT = *invitation;
	kos_scratch.exec_extent.exec.path = (uint16_t)path;
	kos_scratch.exec_extent.exec.length = path_length;
	kos_scratch.exec_extent.exec.args = (uint16_t)args;
	kos_scratch.exec_extent.exec.args_length = args_length;
	kos_scratch.exec_extent.base = base;
	kos_scratch.exec_extent.length = length;
	result = kos_exec_extent_gate();

	memset((void *)KOS_EXEC_OUT, 0, KOS_EXEC_BYTES);
	if (!kos_exec_ran) return result;
	*status = (uint16_t)result;
	return 0;
}
