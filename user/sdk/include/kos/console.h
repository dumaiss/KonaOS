/**
 * console.h: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#ifndef KOS_SDK_CONSOLE_H
#define KOS_SDK_CONSOLE_H

#include "kos/types.h"
#include "kos/errno.h"
#include "kos/process.h"
#include "kos/console_render.h"

/* Line-editor capacity: at most KOS_LINE_MAX characters plus a NUL. */
#define KOS_LINE_MAX 80

/**
 * Enter foreground presentation before interactive input. A kernel-launched
 * root drains at most 160 bytes per selected source. A cooperating child
 * consumes its invitation once. Serial and file output do not claim VIDEO.
 * Returns zero or a negative error. Serialized use outside callbacks only.
 * First ordinary display output enters automatically. Exit retires custody.
 */
int console_start(void);

/** Enable secondary serial input for a recovery monitor. Take one byte
 * saved by the local input scanner while the keyboard owns input or return
 * -KOS_EAGAIN. No hardware read. Call before polling the first key and
 * after each empty poll. Serial-only and rescue-owner input stay on stdin. */
int console_aux_read(void);

/** Flush output and retire this process's session rights, returning zero
 * or a negative error. An invited child attempts its reply before release.
 * After a KOS_EXEC_PAUSE launch the first successful local terminal owner
 * with delivered output waits here or at exit for Space then period before
 * releasing VIDEO. Queued input is discarded at that boundary. Failed or
 * short sends, missing INPUT, redirected or serial output and unavailable
 * HID dependencies suppress the wait. The driver cannot detect a missing
 * physical keyboard or link loss with a retained dependency. Such failures
 * can leave an interactive wait pending indefinitely. Foreground only. */
int console_close(void);

/* Nonnegative console_run results always mean a child completed. */
#define CONSOLE_PRESERVED 0
#define CONSOLE_FRESH     1
#define CONSOLE_RESTART   2
#define CONSOLE_LOST      3

/**
 * Run a synchronous foreground program. Path and tail obey run's bounds.
 * Negative results mean no child ran and leave status unchanged. Otherwise
 * status receives all 16 child bits, including a possible negative value.
 * PRESERVED retains pixels. FRESH starts a new display after displacement.
 * RESTART asks the publisher to close and start before further launches
 * because a committed reply was lost. LOST means restoration failed and
 * the session was retired. Never retry the child after any of these four.
 */
int console_run(const char *path, const char *args, int *status);

/**
 * Apply console_run's custody and result contract to a checked native file
 * extent. Resolve the range and release reader handles before calling.
 * Pass the same path used for resolution and a private writable status
 * word. The console invitation uses the bounded loader's ordinary flags.
 * This optional entry links with libapp.
 */
int console_run_extent(const char *path, const char *args, uint32_t base,
		       uint32_t length, int *status);

/** Open the menus of the desktop if the program runs below its menu bar, for
 * F10 in a program without menus of its own. No effect elsewhere. */
void console_menu(void);

/** Flush text then place the local arrow at x=0..509, y=0..207. Negative x
 * hides it. Returns zero or a negative error, including ENOTSUP remotely. */
int console_pointer(int x, int y);

/** Submit one packed 4-bit row on the local 512-pixel bitmap, after pending
 * text. x is even, y is 0..207, pixels supplies 1..128 bytes, high nibble
 * first. Return zero or a negative error. The caller retains the row. */
int console_bitmap(uint16_t x, uint8_t y, const uint8_t *pixels, uint8_t bytes);

/**
 * Attempt buffered console and stream flushes, retire the session and exit
 * with status low16bits. Does not return under accepted kernel contract;
 * cleanup/flush effects are attempts. Shared low-data staging and permanent
 * exit code required.
 */
void exit(int status);

/**
 * Append to the 128-byte output batch or flush and send directly if it
 * would overflow. Borrow up to 4096 readable bytes in the user range.
 * Return accepted length, short count or negative error. Empty calls
 * return zero. Buffered acceptance does not guarantee delivery.
 */
int console_write(const char *buf, unsigned int len);
/**
 * Borrow up to 4096 writable user bytes. Return zero for an empty call,
 * otherwise attempt pending output, then read the current input route.
 * Return byte count or a negative error. A refused range consumes nothing.
 */
int console_read(char *buf, unsigned int len);
/**
 * Attempt pending output then report input readiness or a negative error.
 * A selected rescue byte remains held until read. Files lack POLL.
 */
int console_poll(void);
/**
 * Append the low byte to shared console output and ignore any flush error;
 * return that byte as0..255. An explicit later flush cannot recover an already
 * discarded failed batch.
 */
int putchar(int ch);
/**
 * Clear console_len BEFORE sending buffered bytes, so failures and short
 * writes discard that batch. Return first negative send result or0;
 * nonnegative short counts are treated as success. Serialized per-program
 * buffer ownership is required.
 */
int console_flush(void);

/**
 * Flush pending output, then validate the entire immutable user stream
 * (up to 4096 bytes) before executing any record. Return length on success
 * or a negative error. ENOTSUP requests ANSI fallback. A late route error
 * can follow completed records. Never replay a partially applied stream.
 */
int console_render(const void *stream, unsigned int length);

/**
 * Fill a writable user record with the standard output grid and current
 * capabilities. Return zero or a negative error. Tee disables RENDER.
 */
int console_info(struct kconsole_info *out);

/** Applications placing the terminal in replaceable CODE must define
 * its inclusive base and exclusive end in permanent storage. Flat links
 * use the archive default {0,0}. */
extern const uint16_t console_window[2];

/**
 * Require writable nonnull six-byte record (SDK performs direct copy).
 * Marshal GETINFO through shared scratch, copy after success and return6 or
 * negative syscall error. bank field is process page-zero identity, not
 * physical-bank ownership.
 */
int getinfo(struct kos_info_record *record);

/**
 * Require readable NUL-terminated text; scan its length before console_write,
 * omitting the terminator. Return0 for empty text or console_write result; no
 * NULL validation before scanning.
 */
int console_puts(const char *text);

/**
 * Attempt console_flush and ignore its error, then retry single-byte
 * console_read on0 or -KOS_EAGAIN with a kernel input wait. Return unsigned
 * byte0..255 on one-byte success and reset fast pacing; return other negative
 * input errors. No lossless-controller or successful-prompt guarantee.
 */
int getchar(void);

/**
 * Require writable nonnull buffer of capacity bytes; capacity0 returns
 * -KOS_EINVAL. Edit BS/DEL, ignore other controls, ring and continue when
 * full. On CR/LF success append NUL, attempt CRLF echo and return length;
 * echo/flush errors are ignored. Negative input returns immediately and
 * partial buffer may lack NUL. Static CR suppression spans calls, so line
 * editing is nonreentrant.
 */
int console_readline(char *buffer, unsigned int capacity);

#endif /* KOS_SDK_CONSOLE_H */
