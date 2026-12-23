/**
 * truncate.c: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#include "kos.h"
#include "kos/protocol.h"

/**
 *  Send FILE TRUNCATE with the new length in DE (low) and HL (high).
 * @see user/sdk/include/kos/fs.h for caller contract.
 */
int truncate(unsigned int handle, unsigned long length)
{
	struct kos_msg msg;

	msg.op = KFILE_OP_TRUNCATE;
	msg.de = (uint16_t)length;
	msg.hl = (uint16_t)(length >> 16);
	msg.word = 0u;
	return kos_call((unsigned char)handle, &msg);
}
