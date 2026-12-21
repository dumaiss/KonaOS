/** Typed controller diagnostic. The IOC driver owns the exchange and reply. */
#include "kos.h"
#include "kos/protocol.h"
#include "../include/kos/diag.h"

/** Borrow one ordinary channel and never repeat the exchange on failure. */
int diag_ioc_firmware(void)
{
	struct kos_msg msg;
	unsigned char type;
	int rc;
	int handle = bind("/dev/ioc", 0, &type);

	if (handle < 0) return handle;
	msg.op = KIOC_OP_FIRMWARE;
	msg.de = msg.hl = msg.word = 0;
	rc = type == KOS_TYPE_IOC ? kos_call(handle, &msg) : -KOS_ENODEV;
	(void)unbind(handle);
	return rc;
}
