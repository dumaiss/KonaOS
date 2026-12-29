/* KonaOS namespace acceptance: the client programs' raw call layer and
 * output (test artifact; tests/ns/nscall.asm, tests/ns/nsout.c).
 *
 * ns_call is one RST 20h channel call in the register ABI
 * (kernel/ipc/ipc_call.asm): handle in A, op in B, DE and HL arguments,
 * IX a buffer and IY its buffer word.  It returns the provider's HL, or
 * -errno for a refusal, and stores the provider's DE and BC.
 */

#ifndef KONAOS_TARGET_NS_CLIENT_H
#define KONAOS_TARGET_NS_CLIENT_H

/* Buffer word: bits 0-12 length, bits 14-15 direction. */
#define NS_DIR_IN    1u
#define NS_DIR_OUT   2u
#define NS_DIR_INOUT 3u
#define NS_WORD(dir, length) ((unsigned int)(((unsigned int)(dir) << 14) | (length)))

/* The startup block's standard channel handles (abi/kos/process.h). */
#define NS_STARTUP_STDOUT ((volatile unsigned char *)0x00FE)
#define NS_STARTUP_STDIN  ((volatile unsigned char *)0x00FF)

/* A channel handle: generation 1-7 in bits 5-7, local row 0-15 in bits 0-4. */
#define NS_ROWS 16u
#define NS_HANDLE_ROW(h) ((unsigned char)(h) & 0x1Fu)
#define NS_HANDLE_GEN(h) ((unsigned char)(h) >> 5)
#define NS_HANDLE_OK(h) ns_handle_ok((int)(h))
int ns_handle_ok(int handle);

struct ns_msg {
	unsigned char op;
	unsigned char pad;
	unsigned int de;
	unsigned int hl;
	unsigned int buffer;
	unsigned int word;
	unsigned int reply_de;
	unsigned int reply_bc;
};

int ns_call(unsigned char handle, struct ns_msg *msg);
/* IX and IY as the last ns_call's RST 20h returned them. */
extern unsigned int ns_after_ix;
extern unsigned int ns_after_iy;
/* 1 when the last ns_call returned carry (a structural refusal), else 0. */
extern unsigned char ns_after_carry;
int ns_syscall(unsigned char number, void *block);
void ns_putc(char c);

/* One call with op and DE, no buffer. */
int ns_simple(unsigned char handle, unsigned char op, unsigned int de);
/* The message ns_simple used: its reply words. */
extern struct ns_msg ns_last;

void ns_puts(const char *s);
void ns_dec(int value);
void ns_hex(unsigned int value);
/* "label" then value then CR LF. */
void ns_line(const char *label, int value);

#endif /* KONAOS_TARGET_NS_CLIENT_H */
