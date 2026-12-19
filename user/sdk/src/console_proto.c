/**
 * console_proto.c: SDK implementation/contracts. Public declarations
 * own caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"

#include "kos/protocol.h"
#include "kos_internal.h"

/* One output buffer per program: a screen line's worth, and a descriptor
 * well inside the 4,096 bytes the protocol allows. */
#define KOS_CONSOLE_BUF_SIZE 128u

/**
 * Per-program singleton128-byte output batch and valid length. console_append
 * writes; console_flush clears length before send even on failure. Serialized
 * callers only; no sticky output-error state.
 */
static char console_buf[KOS_CONSOLE_BUF_SIZE];
/**
 * Per-program singleton128-byte output batch and valid length. console_append
 * writes; console_flush clears length before send even on failure. Serialized
 * callers only; no sticky output-error state.
 */
static unsigned int console_len;

/* The stream layer's exit hook: `fopen` sets it, so a program that never
 * opens a stream links none of the stream code while exit still flushes
 * whatever a program did open. */
/** Optional program-lifetime stream exit hook, NULL until fopen installs kos_stdio_flush_all. Exit calls it after console flush and ignores failures; it is shared mutable SDK state. */
void (*kos_stream_flush)(void);

/**
 * Send len bytes (1..4096) as one console WRITE on the standard output
 * channel, the bytes as the request's IN buffer. Caller owns the bytes until
 * the synchronous reply; return the bytes written or a negative error. No
 * retry of a short provider write.
 */
static int console_send(const char *buf, unsigned int len)
{
	struct kos_msg msg;

	if (len > KOS_IPC_BUF_MAX) {
		return -KOS_EINVAL;
	}
	msg.op = KCONSOLE_OP_WRITE;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = (void *)buf;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_IN, len);
	return kos_call(kos_stdout_channel(), &msg);
}

/**
 *  Clear console_len BEFORE sending buffered bytes, so failures and short
 * writes discard that batch.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int console_flush(void)
{
	int result = 0;

	if (console_len != 0u) {
		unsigned int len = console_len;
		int sent;

		/* The bytes are consumed whether the write succeeds or
		 * not: the buffer never replays them. */
		console_len = 0u;
		sent = console_send(console_buf, len);
		result = sent < 0 ? sent : 0;
	}
	return result;
}

/**
 * Append one byte to the program buffer, flushing when full or newline; return
 * the triggered flush error or0. Caller maintains console_len below128; flush
 * consumes the batch even on failure.
 */
static int console_append(char c)
{
	int result = 0;

	console_buf[console_len] = c;
	++console_len;
	if (console_len == KOS_CONSOLE_BUF_SIZE || c == '\n') {
		result = console_flush();
	}
	return result;
}

/**
 *  Return0 for length0 before pointer validation; NULL with nonzero length is
 * EINVAL.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int console_write(const char *buf, unsigned int len)
{
	unsigned int i;
	int result = 0;

	if (len == 0u) {
		return 0;
	}
	if (buf == (const char *)0) {
		return -KOS_EINVAL;
	}
	if (len > KOS_CONSOLE_BUF_SIZE - console_len) {
		result = console_flush();
		if (result < 0) {
			return result;
		}
		return console_send(buf, len);
	}
	for (i = 0u; i < len; ++i) {
		int flushed = console_append(buf[i]);

		if (flushed < 0 && result == 0) {
			result = flushed;
		}
	}
	return result == 0 ? (int)len : result;
}

/**
 *  Return0 for length0; reject NULL nonempty buffer with EINVAL.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int console_read(char *buf, unsigned int len)
{
	struct kos_msg msg;

	if (len == 0) {
		return 0;
	}
	if (buf == (char *)0 || len > KOS_IPC_BUF_MAX) {
		return -KOS_EINVAL;
	}
	(void)console_flush();
	msg.op = KCONSOLE_OP_READ;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = buf;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_OUT, len);
	return kos_call(kos_stdin_channel(), &msg);
}

/**
 *  Ignore pending-output flush errors and issue a buffer-free POLL on the
 * standard input channel; return provider readiness or negative call result.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int console_poll(void)
{
	struct kos_msg msg;

	(void)console_flush();
	msg.op = KCONSOLE_OP_POLL;
	msg.de = 0u;
	msg.hl = 0u;
	msg.word = 0u;
	return kos_call(kos_stdin_channel(), &msg);
}

/**
 *  Append the low byte to shared console output and ignore any flush error;
 * return that byte as0..255.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int putchar(int ch)
{
	(void)console_append((char)(unsigned char)ch);
	return (int)(unsigned char)ch;
}

/**
 * Attempt console flush, then invoke the stream hook when installed; ignore
 * all results. The hook is installed by fopen; exit flushing does not prove
 * delivery.
 */
void kos_exit_flush(void)
{
	(void)console_flush();
	if (kos_stream_flush != (void (*)(void))0) {
		kos_stream_flush();
	}
}
