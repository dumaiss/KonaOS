/*
 * KonaOS VFS part: /fs, the forwarding provider.
 *
 * Everything below /fs belongs to the build's filesystem driver endpoint
 * (the host-built `/fs` publication). The VFS forwards the path remainder
 * with a nucleus peer call; it holds no FAT semantics. Register forms
 * (abi/kos/protocol.h, filesystem namespace protocol):
 *   OPEN    HL = path, DE = KFS_O_* flags; HL = the file object.
 *   MKDIR, RMDIR, UNLINK  HL = path.
 *   RENAME  HL = path, DE = new path.
 *   STAT    HL = path, IY = OUT buffer of 16 bytes (struct kfs_stat).
 *   ENUM    HL = path, DE = cookie, IY = OUT buffer: the caller's entry
 *           array; HL = entries written, reply DE = next cookie.
 * Paths are NUL-terminated, start with '/' ("/" for the root) and lie in
 * the fixed VFS workspace, so the driver reads them in place.
 */

#include "kernel/vfs/vfs.h"
#include "kernel/ipc/ipc.h"
#include "kernel/memory/pages.h"

#include "kernel.h"
#include "kos/errno.h"
#include "process.h"

#include "kos/protocol.h"

/** Boot publication-selected filesystem driver endpoint; 0 means unavailable. */
uint8_t vfs_ns_fs_endpoint;

/** The filesystem root, "/", in fixed memory the driver can read. */
static const char *ns_fs_path(const char *rel)
{
	if (rel[0] != '\0') {
		return rel;
	}
	VFS_WS_IN_B[0] = '/';
	VFS_WS_IN_B[1] = '\0';
	return VFS_WS_IN_B;
}

/** Fill msg for op with path in HL and nothing else. */
static void ns_fs_msg(struct kos_ipc_msg *msg, uint8_t op, const char *rel)
{
	msg->op = op;
	msg->object = 0u;
	msg->de = 0u;
	msg->hl = (uint16_t)ns_fs_path(rel);
	msg->buffer = 0u;
	msg->word = 0u;
}

int vfs_fs_open(const char *rel, uint16_t flags, struct vfs_open *out)
{
	struct kos_ipc_msg msg;
	int16_t result;

	if ((flags & (uint16_t)~(uint16_t)(KFS_O_READ | KFS_O_WRITE | KFS_O_CREATE |
					     KFS_O_EXCL | KFS_O_TRUNC)) != 0u) {
		return -KOS_EINVAL;
	}
	ns_fs_msg(&msg, KFS_OP_OPEN, rel);
	msg.de = flags;
	result = kos_ipc_call(vfs_ns_fs_endpoint, &msg);
	if (result < 0) {
		return result;
	}
	out->endpoint = vfs_ns_fs_endpoint;
	out->object = (uint8_t)result;
	out->type = KOS_TYPE_FILE;
	out->kind = 0u;
	return 0;
}

int vfs_fs_op(uint8_t op, const char *rel, const char *rel_b,
	      struct kfs_stat *st)
{
	struct kos_ipc_msg msg;
	int16_t result;

	ns_fs_msg(&msg, op, rel);
	if (op == KFS_OP_RENAME) {
		if (rel_b[0] == '\0') {
			return -KOS_EINVAL;
		}
		msg.de = (uint16_t)rel_b;
	} else if (op == KFS_OP_STAT) {
		msg.buffer = (uint16_t)st;
		msg.word = IPC_BUF_WORD(IPC_DIR_OUT, sizeof(*st));
	}
	result = kos_ipc_call(vfs_ns_fs_endpoint, &msg);
	return result < 0 ? result : 0;
}

/**
 * Enumerate through the filesystem endpoint straight into the caller's
 * buffer: the request names the caller's pages (a prepared slot image), so
 * the driver copies the entries out itself. At most 4096 bytes, whole
 * entries, per call; the cookie carries the rest.
 */
int vfs_enum_fs(const char *rel, uint16_t *cookie, uint16_t out,
		uint16_t out_size, uint16_t *count)
{
	struct kos_ipc_msg msg;
	struct ipc_slot_image image;
	const uint8_t *map = kos_caller_map();
	int16_t result;

	if (out_size > IPC_BUF_MAX) {
		out_size = (uint16_t)(IPC_BUF_MAX - IPC_BUF_MAX % KOS_NS_ENTRY_SIZE);
	}
	image.addr = out;
	image.length = out_size;
	image.dir = IPC_DIR_OUT;
	image.page0 = map[out >> 13];
	image.page1 = map[(out >> 13) + 1u];
	ns_fs_msg(&msg, KFS_OP_ENUM, rel);
	msg.de = *cookie;
	msg.buffer = (uint16_t)&image;
	msg.word = IPC_BUF_WORD(IPC_DIR_OUT, out_size);
	result = kos_ipc_call_pages(vfs_ns_fs_endpoint, &msg);
	if (result < 0) {
		return result;
	}
	*count = (uint16_t)result;
	*cookie = msg.reply_de;
	return 0;
}
