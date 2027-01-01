/* Keep optional observe/arm wrappers out of ordinary EXEC clients. */
#include "kos.h"

/** Publish the epoch returned by WATCH, even if a callback ran on exit. */
static int observe(uint8_t op, struct kos_wait_token *token)
{
	struct kos_pid wire;
	int rc;
	if (!token) return -KOS_EINVAL;
	rc = kos_process_event(op, &wire);
	if (!rc) token->epoch = wire.generation;
	return rc;
}

/** Never re-observe here. The caller already tested its predicate. */
static int arm(uint8_t op, const struct kos_wait_token *token, uint8_t tag)
{
	struct kos_pid wire;
	if (!token) return -KOS_EINVAL;
	wire.slot = tag;
	wire.generation = token->epoch;
	return kos_process_event(op, &wire);
}

int kos_observe(struct kos_wait_token *token)
{
	return observe(KOS_WAIT_OBSERVE, token);
}

int kos_wait_signal(const struct kos_wait_token *token)
{
	return arm(KOS_WAIT_SIGNAL, token, 0);
}

int kos_wait_input(const struct kos_wait_token *token)
{
	return arm(KOS_WAIT_INPUT, token, 0);
}

int kos_observe_keys(struct kos_wait_token *token)
{
	return observe(KOS_WAIT_WATCH_KEYS, token);
}

int kos_wait_keys(const struct kos_wait_token *token, uint8_t keyboard)
{
	return arm(KOS_WAIT_KEYS, token, keyboard);
}

int kos_wait_pointer(const struct kos_wait_token *token, uint8_t keyboard)
{
	return arm(KOS_WAIT_POINTER, token, keyboard);
}

int kos_observe_events(struct kos_wait_token *token)
{
	return observe(KOS_WAIT_WATCH_EVENTS, token);
}

int kos_wait_events(const struct kos_wait_token *token)
{
	return arm(KOS_WAIT_EVENTS, token, 0);
}
