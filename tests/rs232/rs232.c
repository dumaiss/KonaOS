/* Try /dev/serial/1 with a loopback plug: what is sent comes back.
 *
 * The client of docs/driver-example.md, and the outcome program of
 * tests/test_rs232.py. It prints one line for each operation. */

#include "kos.h"
#include "kos/protocol.h"

#define PORT "/dev/serial/1"

static unsigned char port;
static char data[16];

/* One call; a nonzero length passes `data` in direction dir. */
static int ask(uint8_t op, uint16_t arg, uint16_t length, uint8_t dir)
{
	struct kos_msg msg;

	msg.op = op;
	msg.de = arg;
	msg.hl = 0u;
	msg.buffer = data;
	msg.word = length != 0u ? KOS_IPC_BUF_WORD(dir, length) : 0u;
	return kos_call(port, &msg);
}

/* Collect up to `want` bytes; give up after a while without one. */
static unsigned int collect(unsigned int want)
{
	unsigned int got = 0u;
	unsigned int idle = 0u;
	int result;

	while (got < want && idle < 2000u) {
		result = ask(KSIO_OP_GETC, 0u, 0u, 0u);
		if (result == -KOS_EAGAIN) {
			++idle;
			continue;
		}
		if (result < 0) {
			break;
		}
		idle = 0u;
		data[got++] = (char)result;
	}
	data[got] = '\0';
	return got;
}

int main(void)
{
	unsigned char type = 0u;
	unsigned char i;
	int handle;
	int held;
	int result;

	handle = bind(PORT, 0u, &type);
	printf("rs232: bind %d type %u\r\n", handle < 0 ? handle : 0,
	       (unsigned int)type);
	if (handle < 0) {
		return 1;
	}
	port = (unsigned char)handle;

	result = ask(KSIO_OP_INFO, 0u, KSIO_INFO_SIZE, KOS_IPC_DIR_OUT);
	printf("rs232: info %d", result);
	for (i = 0u; i < KSIO_INFO_SIZE; ++i) {
		printf(" %02x", (unsigned int)(unsigned char)data[i]);
	}
	printf("\r\n");

	result = ask(KSIO_OP_PUTC, 'K', 0u, 0u);
	printf("rs232: putc %d\r\n", result);
	result = (int)collect(1u);
	printf("rs232: back %d %s\r\n", result, data);

	/* Three bytes fit into the receiver while the driver sends. */
	memcpy(data, "ona", 3u);
	result = ask(KSIO_OP_WRITE, 0u, 3u, KOS_IPC_DIR_IN);
	printf("rs232: write %d\r\n", result);
	result = (int)collect(3u);
	printf("rs232: back %d %s\r\n", result, data);
	printf("rs232: empty %d %d %d\r\n", ask(KSIO_OP_POLL, 0u, 0u, 0u),
	       ask(KSIO_OP_GETC, 0u, 0u, 0u),
	       ask(KSIO_OP_READ, 0u, 16u, KOS_IPC_DIR_OUT));
	printf("rs232: wrong %d %d\r\n",
	       ask(KSIO_OP_WRITE, 0u, 3u, KOS_IPC_DIR_OUT),
	       ask(7u, 0u, 0u, 0u));

	held = bind(PORT, KOS_BIND_EXCLUSIVE, &type);
	printf("rs232: hold %d\r\n", held < 0 ? held : 0);
	if (held >= 0) {
		result = bind(PORT, KOS_BIND_EXCLUSIVE, &type);
		printf("rs232: second %d\r\n", result);
		printf("rs232: held %d %d %d\r\n",
		       ask(KSIO_OP_PUTC, 'x', 0u, 0u),
		       ask(KSIO_OP_POLL, 0u, 0u, 0u),
		       ask(KSIO_OP_GETC, 0u, 0u, 0u));
		unbind((unsigned char)held);
		result = ask(KSIO_OP_PUTC, '!', 0u, 0u);
		printf("rs232: after %d\r\n", result);
		result = (int)collect(1u);
		printf("rs232: back %d %s\r\n", result, data);
	}
	printf("rs232: done\r\n");
	return 0;
}
