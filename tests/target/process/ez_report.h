/* The zone fixtures need their mapped windows free of display state. */
#ifndef EZ_REPORT_H
#define EZ_REPORT_H
#include "kos/protocol.h"

static int serial;

/** Report through a SERIAL channel. Preserve the measured mapping. */
static void report(const char *label)
{
	struct kos_msg msg;
	int length = strlen(label);

	msg.op = KSIO_OP_WRITE;
	msg.de = msg.hl = 0;
	msg.buffer = (void *)label;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_IN, length);
	if (kos_call((unsigned char)serial, &msg) != length) {
		++failures;
	}
}

/** Check the route before issuing typed requests. */
static int report_start(void)
{
	unsigned char type;

	serial = bind("/dev/serial/0", 0, &type);
	return serial >= 0 && type == KOS_TYPE_SERIAL;
}
#endif
