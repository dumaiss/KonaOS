/* KonaOS IPC acceptance: the `fat` synthetic provider (test artifact).
 *
 * Middle of the vfs -> fat -> ioc chain.  It discovers the IOC endpoint at
 * init, forwards the read, and in the staged variant moves the 512-byte
 * block from the IOC buffer into its own staging buffer through the
 * nucleus same-domain move primitive, then rewrites the reply's block
 * address so the block travels up the chain by descriptor, never by raw
 * cross-domain pointer.  Its bulk segment (fat_bulk.c) stands in for a
 * block cache, which FAT_BULK delivers straight to a caller descriptor.
 */

#include "kos/errno.h"
#include "driver.h"

#include "ipc_test.h"

static const struct driver_api *api;
static uint8_t ioc_handle;
static uint8_t fat_block[IPC_BLOCK_BYTES];
static uint16_t fat_block_address;

static int16_t fat_read(struct kos_ipc_frame *frame)
{
	struct kos_ipc_frame inner = *frame;
	int16_t result;

	result = api->call(ioc_handle, IPC_OP_IOC_READ, &inner);
	if (result < 0) {
		return result;
	}
	if ((frame->flags & IPC_FRAME_STAGED) != 0u) {
		uint16_t source = IPC_FRAME_WORD(inner.payload, 0u);
		uint16_t length = IPC_FRAME_WORD(inner.payload, 2u);

		result = api->move(source, (uint16_t)fat_block, length);
		if (result < 0) {
			return result;
		}
		inner.payload[0] = IPC_WORD_LO(fat_block_address);
		inner.payload[1] = IPC_WORD_HI(fat_block_address);
		inner.payload[2] = IPC_WORD_LO(length);
		inner.payload[3] = IPC_WORD_HI(length);
	}
	*frame = inner;
	return result;
}

/* The bulk_copy_out probe and refusal to map a cache as a low-page span.
 * The echo provider separately exercises copying while a real span is open. */
static int16_t fat_bulk_copy(struct kos_ipc_frame *frame)
{
	const uint8_t *p = frame->payload;
	uint8_t desc = (p[IPC_BULK_ARG_FORGE] != 0u) ? p[IPC_BULK_ARG_ID]
						    : frame->desc;
	uint16_t at = IPC_FRAME_WORD(p, IPC_BULK_ARG_AT);
	uint16_t from = IPC_FRAME_WORD(p, IPC_BULK_ARG_FROM);
	uint16_t length = IPC_FRAME_WORD(p, IPC_BULK_ARG_LEN);
	uint8_t span = p[IPC_BULK_ARG_SPAN];
	if (span != 0u) {
		return api->bulk_map();
	}
	return api->bulk_copy_out(desc, at, from, length);
}

/* The manifest names this symbol for the checked link to bind its native
 * CODE entry. */
int16_t fat_dispatch(struct kos_ipc_frame *frame)
{
	if (frame->op == IPC_OP_FAT_BULK) {
		return fat_bulk_copy(frame);
	}
	if (frame->op != IPC_OP_FAT_READ) {
		return -KOS_EINVAL;
	}
	return fat_read(frame);
}

uint8_t ipc_fat_init(const struct driver_boot *boot)
{
	api = boot->api;
	fat_block_address = (uint16_t)fat_block;
	/* Manifest dependency 0: the IOC transport, resolved to its
	 * endpoint number by the host packer - the provider never looks a
	 * peer up at run time. */
	ioc_handle = boot->deps[0];
	return 0u;
}
