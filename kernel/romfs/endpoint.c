/*
 * The ROMFS FILE endpoint: an ordinary channel-call provider in the loader
 * CODE group, serving /system files.
 *
 * The VFS opens a file for bind (and exec for its program) with a nucleus
 * peer call (KFS_OP_OPEN); the object the endpoint returns is an index into
 * its own open records, which live in this group's DATA.  Clients then call
 * READ, SEEK and META on the channel; RELEASE closes the record when the
 * last channel naming it goes.  OPEN and RELEASE are accepted only from the
 * nucleus (caller identity IPC_CALLER_PROVIDER alone), so a client can
 * neither open records nor close one it does not hold.
 *
 * Register forms (abi/kos/protocol.h, FILE protocol):
 *   OPEN    HL = NUL-terminated name below /system without its leading '/'
 *           (fixed or common memory), DE = KFS_O_* flags.  HL = object,
 *           reply DE = the entry's ROMFS_FLAG_* kind.
 *   READ    IY = OUT buffer; reads up to its length from the position.
 *           HL = bytes read (0 at end of file).
 *   SEEK    IY = IN buffer of 5 bytes: whence, then a signed 32-bit offset.
 *           HL = 0, reply DE = position bits 0-15, BC = bits 16-31.
 *   META    IY = OUT buffer of 16 bytes: struct kfs_stat.  HL = 0.
 *   SYNC    HL = 0.  WRITE, TRUNCATE: EROFS.
 *   RELEASE C = object.  HL = 0.
 * Any other operation, a bad object or a missing buffer: EINVAL.
 *
 * The handler runs on the driver stack with the loader CODE pair at
 * windows 3-4 (its DATA follows the boot code inside that pair). READ
 * moves ROM bytes to the physical pages captured by the request token.
 */

#include "kos/errno.h"
#include "kos/fs.h"
#include "kos/protocol.h"
#include "romfs.h"
#include "mod.h"
#include "kernel/ipc/ipc_core.h"
#include "kernel/romfs/endpoint.h"
#include "kernel/memory/view.h"
#include "driver_bindings.h"

#define ROMFS_EP_FILES 24u

/** One open /system file: its directory record, position and use. */
struct romfs_open {
	romfs_file_t file;
	uint32_t position;
	uint8_t used;
};

/** Open records, indexed by object. */
static struct romfs_open romfs_open_files[ROMFS_EP_FILES];

extern const struct kos_view sr_views[];
extern uint8_t ipc_irq_active;
/** The register entry (kernel/romfs/endpoint_entry.asm). */
extern void romfs_endpoint_entry(void);

/**
 * The handler's view of the register message, built on the driver stack by
 * romfs_endpoint_entry: F and A (caller), C (object) and B (op), DE, HL,
 * IY (buffer word), IX (token), then the reply words it returns in DE, BC.
 */
struct romfs_msg {
	uint8_t flags;
	uint8_t caller;
	uint8_t object;
	uint8_t op;
	uint16_t de;
	uint16_t hl;
	uint16_t word;
	uint16_t token;
	uint16_t reply_de;
	uint16_t reply_bc;
};

/** Buffer length and direction from a buffer word. */
#define msg_length(m) ((m)->word & IPC_BUF_LENGTH_MASK)
#define msg_dir(m) ((uint8_t)((m)->word >> 14))

static int16_t romfs_ep_open(struct romfs_msg *m)
{
	uint8_t object;
	int result;

	if (((uint16_t)m->de & (uint16_t)~(uint16_t)(KFS_O_READ | KFS_O_WRITE | KFS_O_CREATE |
					     KFS_O_EXCL | KFS_O_TRUNC)) != 0u) {
		return -KOS_EINVAL;
	}
	if (((uint16_t)m->de & (uint16_t)(KFS_O_WRITE | KFS_O_CREATE | KFS_O_EXCL |
					  KFS_O_TRUNC)) != 0u) {
		return -KOS_EROFS;
	}
	for (object = 0u; object < ROMFS_EP_FILES; ++object) {
		if (romfs_open_files[object].used == 0u) {
			break;
		}
	}
	if (object >= ROMFS_EP_FILES) {
		return -KOS_EMFILE;
	}
	result = romfs_lookup_ci((const char *)m->hl, &romfs_open_files[object].file);
	if (result != 0) {
		return result == -KOS_EBUSY ? -KOS_EBUSY : -KOS_ENOENT;
	}
	romfs_open_files[object].position = 0u;
	romfs_open_files[object].used = 1u;
	m->reply_de = romfs_open_files[object].file.flags;
	return (int16_t)object;
}

/**
 * Validate the full OUT request before copying, then clamp to EOF and
 * advance by the bytes delivered. Only the captured pages participate in
 * the physical copy; the provider's current map can differ from them.
 */
static int16_t romfs_ep_read(struct romfs_open *open, struct romfs_msg *m)
{
	const struct ipc_slot_image *slot;
	uint16_t wanted = msg_length(m);
	uint8_t map[9];
	uint8_t page;
	uint32_t left;
	int16_t copied;

	if (ipc_irq_active | ipc_bulk_owner) {
		return -KOS_EBUSY;
	}
	slot = ipc_request_slot(m->token);
	if (slot == (const struct ipc_slot_image *)0 ||
	    (msg_dir(m) & IPC_DIR_OUT) == 0u ||
	    (slot->dir & IPC_DIR_OUT) == 0u ||
	    wanted == 0u || wanted > IPC_BUF_MAX || wanted > slot->length ||
	    (uint16_t)(slot->addr + wanted - 1u) < slot->addr) {
		return -KOS_EINVAL;
	}
	if (open->position > open->file.size) {
		return -KOS_EINVAL;
	}
	left = open->file.size - open->position;
	if ((uint32_t)wanted > left) {
		wanted = (uint16_t)left;
	}
	page = (uint8_t)(slot->addr >> 13);
	map[page] = slot->page0;
	map[(uint8_t)(page + 1u)] = slot->page1;
	copied = romfs_read_pages(&open->file, open->position, map,
				  slot->addr, wanted);
	if (copied > 0) {
		open->position += (uint16_t)copied;
	}
	return copied;
}

static int16_t romfs_ep_seek(struct romfs_open *open, struct romfs_msg *m)
{
	uint8_t request[5];
	int32_t base;
	int32_t target;
	int16_t copied;

	if (msg_length(m) < sizeof(request) || (msg_dir(m) & IPC_DIR_IN) == 0u) {
		return -KOS_EINVAL;
	}
	copied = kos_copy_in(m->token, 0u, request, sizeof(request));
	if (copied < 0) {
		return copied;
	}
	if (request[0] == KFS_SEEK_SET) {
		base = 0;
	} else if (request[0] == KFS_SEEK_CUR) {
		base = (int32_t)open->position;
	} else if (request[0] == KFS_SEEK_END) {
		base = (int32_t)open->file.size;
	} else {
		return -KOS_EINVAL;
	}
	target = base + (int32_t)((uint32_t)request[1] | ((uint32_t)request[2] << 8) |
				  ((uint32_t)request[3] << 16) | ((uint32_t)request[4] << 24));
	if (target < 0) {
		return -KOS_EINVAL;
	}
	open->position = (uint32_t)target;
	m->reply_de = (uint16_t)open->position;
	m->reply_bc = (uint16_t)(open->position >> 16);
	return 0;
}

static int16_t romfs_ep_meta(struct romfs_open *open, struct romfs_msg *m)
{
	struct kfs_stat st;
	int16_t copied;

	if (msg_length(m) < sizeof(st) || (msg_dir(m) & IPC_DIR_OUT) == 0u) {
		return -KOS_EINVAL;
	}
	st.type = KFS_TYPE_FILE;
	st.attributes = 0u;
	st.reserved = 0u;
	st.size = open->file.size;
	st.ctime = KFS_TIME_UNKNOWN;
	st.mtime = KFS_TIME_UNKNOWN;
	copied = kos_copy_out(m->token, 0u, &st, sizeof(st));
	return copied < 0 ? copied : 0;
}

/**
 * Handle one request (called by romfs_endpoint_entry).  Returns the signed
 * result for HL; reply words go to m->reply_de and m->reply_bc.
 *
 * Implementation walkthrough:
 * 1. OPEN and RELEASE come only from the nucleus.
 * 2. Every other operation names an open record through C.
 * 3. Dispatch on the FILE operation; ROMFS refuses mutation with EROFS.
 */
int16_t romfs_endpoint(struct romfs_msg *m)
{
	struct romfs_open *open;

	/* Phase 1: nucleus-only lifecycle operations. */
	if (m->op == KFS_OP_OPEN || m->op == KOS_OP_RELEASE) {
		if (m->caller != IPC_CALLER_PROVIDER) {
			return -KOS_EINVAL;
		}
		if (m->op == KFS_OP_OPEN) {
			return romfs_ep_open(m);
		}
	}
	/* Phase 2: the bound record. */
	if (m->object >= ROMFS_EP_FILES || romfs_open_files[m->object].used == 0u) {
		return -KOS_EINVAL;
	}
	open = &romfs_open_files[m->object];
	/* Phase 3: the FILE operations. */
	switch (m->op) {
	case KOS_OP_RELEASE:
		open->used = 0u;
		return 0;
	case KFILE_OP_READ:
		return romfs_ep_read(open, m);
	case KFILE_OP_SEEK:
		return romfs_ep_seek(open, m);
	case KFILE_OP_META:
		return romfs_ep_meta(open, m);
	case KFILE_OP_SYNC:
		return 0;
	case KFILE_OP_WRITE:
	case KFILE_OP_TRUNCATE:
		return -KOS_EROFS;
	default:
		return -KOS_EINVAL;
	}
}

/**
 * Publish endpoint row IPC_EP_ROMFS: the loader CODE pair (this group),
 * no DATA window, the register entry, and MOD_EP_RELEASE so the last
 * channel's release closes the record.  Boot, before the first bind.
 */
void romfs_endpoint_install(void)
{
	struct ipc_ep_row *row = &ipc_ep[IPC_EP_ROMFS];
	const uint8_t *code = sr_views[KOS_BIND_ROMFS_CODE_ID >> 3].pages;
	uint8_t i;

	for (i = 0u; i < ROMFS_EP_FILES; ++i) {
		romfs_open_files[i].used = 0u;
	}
	row->code4 = code[1];
	row->data5 = 0u;
	row->data6 = 0u;
	row->entry = (uint16_t)romfs_endpoint_entry;
	row->flags = MOD_EP_RELEASE;
	row->busy = 0u;
	row->code3 = code[0];
}
