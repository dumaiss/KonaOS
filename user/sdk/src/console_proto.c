/**
 * console_proto.c: SDK implementation/contracts. Public declarations
 * own caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"

#include "kos/protocol.h"
#include "con_internal.h"
#include "../con/terminal.h"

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

/** Private permanent staging, independent of pending output. */
uint8_t con_stage[128];

/** Raw spans stop at visibility edges. A single packed bitmap row or
 * semantic record can straddle an edge and is staged as a unit. */
const uint8_t *con_visible(const uint8_t *p, uint16_t n)
{
    if ((uint16_t)p < console_window[1] && (uint16_t)p + n > console_window[0]) {
        memcpy(con_stage, p, n);
        return con_stage;
    }
    return p;
}

/**
 * Submit files and serial bytes in the caller map. For a local display
 * return through the permanent veneer before touching each next span.
 * A late failure returns the byte count already consumed.
 */
static int console_send(const char *buf, unsigned int len)
{
    /* Foreground submission is serialized. Keep the span cursor in
     * permanent storage while the private terminal owns the CODE window.
     * Reinitialize every field on entry, including after partial errors. */
    static const char *source;
    static uint16_t size, done;
    uint8_t tag = kos_stdout_channel();
    int type = con_type(tag);
    source = buf;
    size = len;
    done = 0;
    if (type == KOS_TYPE_VIDEO || *(const uint8_t *)KOS_EXEC_IN) {
        int rc = console_start();
        if (rc < 0) return rc;
    }
    if (type == KOS_TYPE_SERIAL || type == KOS_TYPE_FILE)
        return con_call(tag, type == KOS_TYPE_SERIAL ? KSIO_OP_WRITE : KFILE_OP_WRITE,
                        0, (void *)source, KOS_IPC_BUF_WORD(KOS_IPC_DIR_IN, size));
    if (type != KOS_TYPE_VIDEO) return -KOS_EINVAL;
    while (done < size) {
        uint16_t n = size - done;
        int rc;
        uint16_t at = (uint16_t)source + done;
        uint16_t edge = at < console_window[0] ? console_window[0] : console_window[1];
        if (edge > at && n > edge - at) n = edge - at;
        if (n > sizeof con_stage) n = sizeof con_stage;
        rc = con_send(con_visible((const uint8_t *)source + done, n), n);
        if (rc < 0) return done ? (int)done : rc;
        done += rc;
        if (rc != n) break;
    }
    return done;
}

/**
 *  Clear console_len BEFORE sending buffered bytes, so failures and short
 * writes discard that batch.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int console_flush(void)
{
    static uint16_t len;
    int sent;
    if (!console_len) return 0;
    len = console_len;
    console_len = 0;
    sent = console_send(console_buf, len);
	if (sent != len) con_pause = 0;
    return sent < 0 ? sent : 0;
}

/**
 * Append one byte to the program buffer, flushing when full or newline; return
 * the triggered flush error or0. Caller maintains console_len below128; flush
 * consumes the batch even on failure.
 */
static int console_append(char c)
{
	int result = 0;

	/* Install once per empty-to-nonempty transition. Direct writes have
	 * no pending batch and need no exit hook. */
	if (console_len == 0u) {
		kos_output_flush = console_flush;
	}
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
	if (!buf || len > KOS_IPC_BUF_MAX || !CON_RANGE(buf, len)) {
		return -KOS_EINVAL;
	}
	if (len > KOS_CONSOLE_BUF_SIZE - console_len) {
		result = console_flush();
		if (result < 0) {
			return result;
		}
		result = console_send(buf, len);
		if (result != len) con_pause = 0;
		return result;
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
 *  Append the low byte to shared console output and ignore any flush error;
 * return that byte as0..255.
 * @see user/sdk/include/kos/console.h for caller contract.
 */
int putchar(int ch)
{
	(void)console_append((char)(unsigned char)ch);
	return (int)(unsigned char)ch;
}
