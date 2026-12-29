/**
 * exec.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"
#include "kos/syscall.h"

#include "kos_internal.h"

/* One-shot launch modifier consumed before entering START. */
uint8_t kos_next_launch;

/** Return the length of a borrowed string, or FFFFh when it exceeds limit. */
uint16_t kos_launch_length(const char *text, uint8_t limit)
{
	uint8_t length = 0u;

	if (text == 0) return 0u;
	while (text[length] != '\0') {
		if (length == limit) return 0xFFFFu;
		++length;
	}
	return length;
}

/** An exact version-zero SDK record. Reserved bytes must all be zero.
 * No publication, routes or session rights accompany this request. */
const struct kos_invitation kos_pause_tag = {0, 0x4b, 0x50, 0, 0, 0, 0, 0, 0};

/** Consume all bytes, including malformed invitations. These disjoint
 * low spans are private to the process and never double as gate scratch. */
unsigned char kos_exec_take(struct kos_invitation *invitation)
{
	*invitation = *(const struct kos_invitation *)KOS_EXEC_IN;
	memset((void *)KOS_EXEC_IN, 0, KOS_EXEC_BYTES);
	return invitation->version;
}

/**
 * Implementation walkthrough:
 * 1. Clear the outgoing slot before any possible refusal.
 * 2. Stage an optional private copy for this one synchronous request.
 * 3. Retire the copy on both return paths before the next launch.
 */
static int exec_launch(const char *path, const char *args,
		       const struct kos_invitation *invitation, unsigned char flush)
{
	unsigned int n = kos_launch_length(path, KOS_PATH_MAX - 1u);
	unsigned int an = kos_launch_length(args, KOS_STARTUP_TAIL_MAX);
	int result;

	/* Phase 1: invalid lengths never leave a live invitation. */
	kos_exec_ran = 0u;
	memset((void *)KOS_EXEC_OUT, 0, KOS_EXEC_BYTES);
	if (!n || n == 0xFFFFu || an == 0xFFFFu) return -KOS_EINVAL;

	/* Phase 2: START copies OUT to a distinct child IN. */
	if (flush && kos_output_flush) (void)kos_output_flush();
	if (invitation) *(struct kos_invitation *)KOS_EXEC_OUT = *invitation;
	kos_scratch.exec.path = (unsigned int)path;
	kos_scratch.exec.length = n;
	kos_scratch.exec.args = (unsigned int)args;
	kos_scratch.exec.args_length = an;
	kos_scratch.start.flags = KOS_START_FOREGROUND | kos_next_launch;
	kos_next_launch = 0;
	result = kos_exec_gate();

	/* Phase 3: the suspended caller retains its own expectation. */
	memset((void *)KOS_EXEC_OUT, 0, KOS_EXEC_BYTES);
	return result;
}

/** Send an optional invitation after the caller has quiesced its clients. */
int kos_exec_launch(const char *path, const char *args,
		    const struct kos_invitation *invitation)
{
	return exec_launch(path, args, invitation && invitation->version ? invitation : 0, 0u);
}

/** The EXEC gate records carry independently of the returned word.
 * Read its discriminator before any other SDK operation. */
int kos_exec_options(const char *path, const char *args, uint16_t *status,
                     uint8_t flags)
{
    int result;
    if (!status || flags > KOS_EXEC_PAUSE) {
        kos_exec_ran = 0;
        memset((void *)KOS_EXEC_OUT, 0, KOS_EXEC_BYTES);
        return -KOS_EINVAL;
    }
    result = exec_launch(path, args, flags ? &kos_pause_tag : 0, 0);
    if (!kos_exec_ran) return result;
    *status = (uint16_t)result;
    return 0;
}

/** Preserve the default behavior for every existing caller. */
int kos_exec_status(const char *path, const char *args, uint16_t *status)
{
    return kos_exec_options(path, args, status, 0);
}

/** Ordinary launches flush only a registered writer. */
int run(const char *path, const char *args)
{
	return exec_launch(path, args, (const struct kos_invitation *)0, 1u);
}
