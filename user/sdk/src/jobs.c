/* Public process operations marshal into the SDK's permanent low window. */
#include "kos.h"
#include "kos_internal.h"

extern int kos_wait_gate(void);

/** Clear the invitation before validating caller-provided native arguments.
 * Publish the returned identity only after the kernel commits the child.
 * For KOS_START_EXTENT the public caller has staged the extent pointer. */
int kos_start_staged(const char *path, const char *args, uint8_t flags,
              uint8_t output, uint8_t input, struct kos_pid *id)
{
	int rc;
	uint16_t n, an;
	memset((void *)KOS_EXEC_OUT, 0, KOS_EXEC_BYTES);
	if (!path || !id) return -KOS_EINVAL;
	n = kos_launch_length(path, KOS_PATH_MAX - 1u);
	an = kos_launch_length(args, KOS_STARTUP_TAIL_MAX);
	if (!n || n == 0xffffu || an == 0xffffu) return -KOS_EINVAL;
	kos_scratch.start.exec.path = (uint16_t)path;
	kos_scratch.start.exec.length = n;
	kos_scratch.start.exec.args = (uint16_t)args;
	kos_scratch.start.exec.args_length = an;
	kos_scratch.start.flags = flags;
	kos_scratch.start.output = output;
	kos_scratch.start.input = input;
	rc = kos_syscall(KOS_SYSCALL_START, &kos_scratch);
	if (!rc) *id = kos_scratch.wait.id;
	return rc;
}

int kos_start(const char *path, const char *args, uint8_t flags,
              uint8_t output, uint8_t input, struct kos_pid *id)
{
	if (flags & KOS_START_EXTENT) return -KOS_EINVAL;
	return kos_start_staged(path, args, flags, output, input, id);
}

/** Carry is independent of status, including successful FFFFh. */
int kos_wait(const struct kos_pid *child, uint8_t poll, uint16_t *status)
{
	int result;
	if (!child || !status || poll > 1u) return -KOS_EINVAL;
	kos_scratch.wait.id = *child;
	kos_scratch.wait.operation = poll;
	kos_exec_ran = 0;
	result = kos_wait_gate();
	if (!kos_exec_ran) return result;
	*status = (uint16_t)result;
	return 0;
}

/** OBSERVE and WATCH return output tokens. Notification and timed readiness
 * share a wait selector but separate their predicates in the kernel. */
int kos_process_event(uint8_t operation, struct kos_pid *token)
{
	int result;
	uint8_t watch = operation == KOS_WAIT_OBSERVE || operation >= KOS_WAIT_WATCH_KEYS;
	if (operation < KOS_WAIT_SIGNAL || operation > KOS_WAIT_WATCH_EVENTS ||
	    (!token && operation != KOS_WAIT_YIELD)) return -KOS_EINVAL;
	if (token && !watch) kos_scratch.wait.id = *token;
	kos_scratch.wait.operation = operation;
	result = kos_syscall(KOS_SYSCALL_WAIT, &kos_scratch);
	if (!result && watch) *token = kos_scratch.wait.id;
	return result;
}
