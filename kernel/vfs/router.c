/*
 * KonaOS VFS part: the root router.
 */
/*
 * The VFS root router and the static namespace providers. Architecture 4.10:
 * the VFS owns `/` and routes a normalized global path, ASCII
 * case-insensitively, by its first component to the three static providers -
 * `/fs`, `/system` and `/dev`. The selected provider owns everything below its
 * root; this module never interprets a provider's internal hierarchy beyond
 * selecting the provider.
 *
 * Bind resolves a path to an opened (endpoint, object) and publishes it as a
 * channel row (kernel/vfs/handles.c); after that the VFS has no part in the
 * channel's calls. /fs files are opened on the filesystem endpoint, whose
 * number comes from the host-built `/fs` publication (a build with no
 * filesystem driver is KOS_ENODEV), and /system files on the ROMFS FILE
 * endpoint (IPC_EP_ROMFS, kernel/romfs/endpoint.c), both with a KFS_OP_OPEN
 * peer call. /dev names come from the host-built publication table: the
 * packer emits one bindable record per `/dev` object from the selected
 * drivers' metadata and the resident loader installs them; installing a
 * record also adds the grouping rows of its parent paths (`/dev/input`,
 * `/dev/serial`), so the table is exactly the flat publication set plus its
 * containers - no driver registers a string at run time.
 *
 * Namespace operations on paths (NS_OP: MKDIR, RMDIR, UNLINK, RENAME, STAT),
 * enumeration and the CWD check route the same way. Path normalization and
 * the caller CWD stay in kernel/vfs/path.c and kernel/vfs/handles.c; the
 * syscall bodies hand this module a canonical absolute path.
 */

#include "kernel/vfs/vfs.h"
#include "kernel/lib/name.h"
#include "kernel/ipc/ipc.h"
#include "kernel/syscall/diag.h"
#include "kernel/memory/pages.h"

#include "kernel.h"
#include "kos/errno.h"
#include "process.h"
#include "kernel/romfs/placement.h"

#include "kos/protocol.h"

/**
 * Open a /system file on the ROMFS endpoint: HL = the name below /system
 * without its '/', DE = flags; the endpoint answers the object in HL and the
 * entry's ROMFS_FLAG_* kind in DE.
 */
static int ns_system_open(const char *rel, uint16_t flags, struct vfs_open *out)
{
	struct kos_ipc_msg msg;
	int16_t result;

	if (rel[0] == '\0') {
		return -KOS_EISDIR;
	}
	msg.op = KFS_OP_OPEN;
	msg.object = 0u;
	msg.de = flags;
	msg.hl = (uint16_t)&rel[1];
	msg.buffer = 0u;
	msg.word = 0u;
	msg.reply_de = 0u;
	result = kos_ipc_call(IPC_EP_ROMFS, &msg);
	if (result < 0) {
		return result;
	}
	out->endpoint = IPC_EP_ROMFS;
	out->object = (uint8_t)result;
	out->type = KOS_TYPE_FILE;
	out->kind = (uint8_t)msg.reply_de;
	return 0;
}

/**
 * Implementation walkthrough:
 * 1. Validate the canonical path and split its provider component.
 * 2. Route /fs, /system and /dev; anything else has no provider.
 */
int vfs_ns_open(const char *norm, uint16_t flags, struct vfs_open *out)
{
	uint16_t length;
	const char *rest;

	/* Phase 1: the provider component. */
	if (norm == (const char *)0 || norm[0] != '/') {
		return -KOS_EINVAL;
	}
	length = vfs_component_length(norm + 1);
	rest = &norm[1u + length];
	/* Phase 2: the provider. */
	if (vfs_component_eq(norm + 1, length, "fs")) {
		if (vfs_ns_fs_endpoint == 0u) {
			return -KOS_ENODEV; /* no filesystem driver in this build */
		}
		if (rest[0] == '\0') {
			return -KOS_EISDIR;
		}
		return vfs_fs_open(rest, flags, out);
	}
	if (vfs_component_eq(norm + 1, length, "system")) {
		return ns_system_open(rest, flags, out);
	}
	if (vfs_component_eq(norm + 1, length, "dev")) {
		return vfs_device_open(rest, flags, out);
	}
	return -KOS_ENOENT;
}

/**
 * Implementation walkthrough:
 * 1. Open the object.
 * 2. Refuse an exclusive bind while another channel holds the object
 *    exclusively; ordinary binds coexist with the holder.
 * 3. Publish the channel. With no free row, refuse before any provider call
 *    (a FILE open is released; a device open made no call).
 * 4. An exclusive bind acquires the device (the endpoint declared release,
 *    which vfs_device_open checked); a refusal withdraws the row.
 */
int vfs_ns_bind(uint8_t pid, const char *norm, uint16_t flags, uint8_t *type)
{
	struct vfs_open open;
	uint8_t exclusive;
	int handle;
	int result;

	if (type == (uint8_t *)0) {
		return -KOS_EINVAL;
	}
	/* Phase 1: the object. */
	result = vfs_ns_open(norm, flags, &open);
	if (result < 0) {
		return result;
	}
	exclusive = (uint8_t)((open.type != KOS_TYPE_FILE &&
			       (flags & KOS_BIND_EXCLUSIVE) != 0u) ? IPC_CH_EXCLUSIVE : 0u);
	/* Phase 2: the provider receives this same private object from
	 * the checked row on CALL, NOTIFY, and release. Only the public
	 * VIDEO leaf can introduce a drawing row. */
	if (open.type == KOS_TYPE_VIDEO && exclusive) {
		if (open.object != 0u) return -KOS_EINVAL;
		open.object = KVIDEO_DRAW_OBJECT;
	}
	result = vfs_channel_conflict(open.endpoint, open.object, exclusive);
	/* Phase 3: the channel. */
	handle = result;
	if (result == 0) {
		handle = vfs_channel_bind(pid, open.endpoint, open.object, exclusive);
		result = handle < 0 ? handle : 0;
	}
	if (result < 0) {
		if (open.type == KOS_TYPE_FILE) {
			vfs_object_release(open.endpoint, open.object);
		}
		return result;
	}
	/* Phase 4: the device hold. */
	if (exclusive != 0u) {
		struct kos_ipc_msg msg;

		msg.op = KOS_OP_ACQUIRE;
		msg.object = open.object;
		msg.de = 0u;
		msg.hl = 0u;
		msg.buffer = 0u;
		msg.word = 0u;
		result = kos_ipc_call(open.endpoint, &msg);
		if (result < 0) {
			vfs_channel_withdraw(pid, (uint8_t)handle);
			return result;
		}
	}
	*type = open.type;
	return handle;
}

/**
 * Validate before changing either ownership domain. No provider is
 * contacted for a type query, refusal or guard allocation.
 *
 * Implementation walkthrough:
 * 1. Resolve the tag against the caller and the actual provider object.
 * 2. Count membership from authoritative rows, without a shadow counter.
 * 3. Mint an ordinary lifetime row or consume a guarded drawing row.
 *    After consumption return a distinct result even on cleanup failure.
 */
int vfs_channel_control(uint8_t pid, uint16_t flags)
{
	struct ipc_chan_row *row = vfs_channel_find(pid, (uint8_t)flags);
	const struct ipc_chan_row *other;
	uint8_t op = (uint8_t)(flags >> 8);
	uint8_t endpoint, type, i;

	/* Phase 1: a guard has no public protocol. */
	if (!row) return -KOS_EINVAL;
	other = IPC_CHANNELS(pid);
	endpoint = row->endpoint & IPC_CH_ENDPOINT_MASK;
	type = vfs_channel_type(endpoint, row->object);
	if (!type) return -KOS_EINVAL;
	if (op == KOS_CHANNEL_TYPE) return type;
	if (type == KOS_TYPE_MOUSE && !row->object && row->endpoint == endpoint) {
		if (op == KOS_MOUSE_NOTIFY_ON) return input_claim(row->tag, endpoint);
		if (op == KOS_MOUSE_NOTIFY_OFF) {
			if (input_mouse_tag && (input_mouse_owner != pid + 1u || row->tag != input_mouse_tag)) return -KOS_EINVAL;
			input_release(pid, row->tag);
			return 0;
		}
	}
	if (type != KOS_TYPE_VIDEO) return -KOS_EINVAL;

	/* Phase 2: the exact endpoint byte also excludes exclusive rows. */
	for (i = 0; i < IPC_CH_ROWS; ++i, ++other) {
		if (other->owner == pid && other->endpoint == endpoint &&
		    other->object == KVIDEO_GUARD_OBJECT) break;
	}

	/* Phase 3: only an owned ordinary row can introduce a guard. */
	if (op == KOS_VIDEO_GUARD && row->endpoint == endpoint && !row->object) {
		if (i != IPC_CH_ROWS) return -KOS_EBUSY;
		return vfs_channel_bind(pid, endpoint, KVIDEO_GUARD_OBJECT, 0u);
	}
	if (op != KOS_VIDEO_YIELD || row->endpoint == endpoint ||
	    row->object != KVIDEO_DRAW_OBJECT || i == IPC_CH_ROWS) return -KOS_EINVAL;
	return vfs_channel_release(row, 1u) ? KOS_YIELD_LOST : 0;
}

int vfs_ns_unbind(uint8_t pid, uint8_t handle)
{
	struct ipc_chan_row *row = vfs_channel_find(pid, handle);

	if (row == (struct ipc_chan_row *)0) {
		return -KOS_EINVAL;
	}
	(void)vfs_channel_release(row, 0u);
	return 0;
}

/* --- enumeration --------------------------------------------------------- */

/**
 * Build one fixed namespace row from borrowed name/name_length and copy it to
 * caller map at out+slot*entrysize. Return EINVAL for empty/oversized name,
 * otherwise 0; bank is ignored. Caller validates destination extent, owns
 * staging serialization and keeps name visible.
 */
int vfs_emit(uint8_t bank, uint16_t out, uint16_t slot,
		   const char *name, uint16_t name_length, uint8_t type,
		   uint8_t flags)
{
	struct kos_ns_entry entry;
	uint8_t i;

	if (name_length == 0u || name_length + 1u > KOS_NS_NAME_MAX) {
		return -KOS_EINVAL;
	}
	entry.type = type;
	entry.flags = flags;
	entry.name_length = (uint8_t)(name_length + 1u);
	entry.reserved = 0u;
	for (i = 0; i < KOS_NS_NAME_MAX; ++i) {
		entry.name[i] = (i < name_length) ? name[i] : '\0';
	}
	(void)bank;
	kos_driver_copy((const uint8_t *)0, (uint16_t)&entry, kos_caller_map(),
		       (uint16_t)(out + slot * KOS_NS_ENTRY_SIZE),
		       KOS_NS_ENTRY_SIZE);
	return 0;
}

/**
 * Test room for slot+1 fixed-size records using repeated addition. Caller
 * guarantees out_size>=KOS_NS_ENTRY_SIZE and bounded slot; otherwise unsigned
 * subtraction is not a general capacity guard. No state change.
 */
uint8_t vfs_room(uint16_t slot, uint16_t out_size)
{
	uint16_t needed = 0u;
	uint16_t index;

	for (index = 0u; index <= slot; ++index) {
		if (needed > (uint16_t)(out_size - KOS_NS_ENTRY_SIZE)) {
			return 0u;
		}
		needed = (uint16_t)(needed + KOS_NS_ENTRY_SIZE);
	}
	return 1u;
}

/**
 * Emit static fs/system/dev container rows from cookie while caller buffer has
 * room. Update count/cookie after each emitted record; return 0 or EFAULT with
 * earlier output retained. Caller validates buffer/cookie/count and owns
 * serialized copy staging.
 */
static int ns_enum_root(uint8_t bank, uint16_t *cookie, uint16_t out,
			uint16_t out_size, uint16_t *count)
{
	static const char names[3][7] = { "fs", "system", "dev" };
	uint16_t slot = 0;

	while (*cookie < 3u && vfs_room(slot, out_size) != 0u) {
		const char *name = names[*cookie];
		uint16_t length = vfs_component_length(name);

		/*
		 * All three root entries are containers; a root itself is not a bindable
		 * object.
		 */
		if (vfs_emit(bank, out, slot, name, length, 0u,
			    KOS_NS_ENTRY_CONTAINER) != 0) {
			return -KOS_EFAULT;
		}
		++*cookie;
		++slot;
		++*count;
	}
	return 0;
}

/**
 * Validate canonical norm, nonnull cookie/count and capacity>=one row; set
 * count 0 then route root/fs/system/dev. Return 0 with count/cookie, or
 * EINVAL/ENODEV/ENOENT/ENOTDIR/provider error; earlier output may remain.
 * Caller prevalidates output address/map and owns serialized path/staging
 * lifetime, cookie is provider-specific cursor.
 */
int vfs_ns_enum(uint8_t bank, const char *norm, uint16_t *cookie,
		uint16_t out, uint16_t out_size, uint16_t *count)
{
	uint16_t length;
	const char *rest;

	if (norm == (const char *)0 || norm[0] != '/' ||
	    cookie == (uint16_t *)0 || count == (uint16_t *)0 ||
	    out_size < KOS_NS_ENTRY_SIZE) {
		return -KOS_EINVAL;
	}
	*count = 0;
	if (norm[1] == '\0') {
		return ns_enum_root(bank, cookie, out, out_size, count);
	}
	length = vfs_component_length(norm + 1);
	rest = &norm[1u + length];
	if (vfs_component_eq(norm + 1, length, "fs")) {
		if (vfs_ns_fs_endpoint == 0u) {
			return -KOS_ENODEV;
		}
		return vfs_enum_fs(rest, cookie, out, out_size, count);
	}
	if (vfs_component_eq(norm + 1, length, "system")) {
		if (rest[0] == '\0') {
			return vfs_enum_romfs(bank, cookie, out, out_size,
					     count);
		}
		return -KOS_ENOTDIR;
	}
	if (vfs_component_eq(norm + 1, length, "dev")) {
		const struct vfs_ns_publication *pub;

		if (rest[0] == '\0') {
			return vfs_enum_device(bank, "", cookie, out, out_size,
					      count);
		}
		pub = vfs_pub_find(rest);
		if (pub == (const struct vfs_ns_publication *)0) {
			return -KOS_ENOENT;
		}
		if (pub->flags == 0u) {
			return -KOS_ENOTDIR; /* a bindable object */
		}
		return vfs_enum_device(bank, rest, cookie, out, out_size,
				      count);
	}
	return -KOS_ENOENT;
}


/* --- namespace operations ------------------------------------------------ */

/**
 * Implementation walkthrough:
 * 1. /system: STAT from the ROMFS directory; every mutation is EROFS.
 * 2. /fs: forward to the filesystem endpoint; RENAME stays inside /fs.
 * 3. The root, a provider root and /dev hold no mutable names.
 */
int vfs_ns_op(uint8_t op, const char *norm, const char *norm_b,
	      struct kfs_stat *st)
{
	if (op < KFS_OP_MKDIR || op > KFS_OP_STAT || norm == (const char *)0 ||
	    norm[0] != '/') {
		return -KOS_EINVAL;
	}
	/* Phase 1: ROMFS. */
	if (vfs_path_under(norm, "/system")) {
		if (op == KFS_OP_STAT) {
			return vfs_romfs_stat(norm + 7, st);
		}
		return -KOS_EROFS;
	}
	/* Phase 2: the filesystem driver. */
	if (vfs_path_under(norm, VFS_NS_FS_ROOT)) {
		if (vfs_ns_fs_endpoint == 0u) {
			return -KOS_ENODEV;
		}
		if (op == KFS_OP_RENAME &&
		    (norm_b == (const char *)0 || !vfs_path_under(norm_b, VFS_NS_FS_ROOT))) {
			return -KOS_EXDEV;
		}
		return vfs_fs_op(op, norm + 3, norm_b == (const char *)0 ? norm_b : norm_b + 3, st);
	}
	/* Phase 3: no provider holds a mutable name here. */
	if (op == KFS_OP_STAT && norm[1] == '\0') {
		st->type = KFS_TYPE_DIR;
		st->attributes = 0u;
		st->reserved = 0u;
		st->size = 0u;
		st->ctime = KFS_TIME_UNKNOWN;
		st->mtime = KFS_TIME_UNKNOWN;
		return 0;
	}
	return vfs_path_under(norm, "/dev") ? -KOS_ENOTSUP : -KOS_ENOENT;
}

/**
 * Check whether a canonical path names a directory. Ask the filesystem
 * endpoint to STAT /fs and its descendants so even the root requires media.
 * /system is flat and /dev grouping names are directories.
 */
int vfs_ns_dir_check(const char *norm, uint8_t *ok)
{
	uint16_t length;
	const char *rel;

	if (norm == (const char *)0 || norm[0] != '/') {
		return -KOS_EINVAL;
	}
	*ok = 1u;
	if (norm[1] == '\0') {
		return 0;
	}
	length = vfs_component_length(norm + 1);
	rel = &norm[1u + length];
	if (vfs_component_eq(norm + 1, length, "fs")) {
		struct kfs_stat st;
		int result;

		if (vfs_ns_fs_endpoint == 0u) {
			return -KOS_ENODEV;
		}
		result = vfs_fs_op(KFS_OP_STAT, rel, (const char *)0, &st);
		if (result < 0) {
			return result;
		}
		*ok = (uint8_t)(st.type == KFS_TYPE_DIR);
		return 0;
	}
	if (vfs_component_eq(norm + 1, length, "system")) {
		return rel[0] == '\0' ? 0 : -KOS_ENOTDIR; /* ROMFS is flat */
	}
	if (vfs_component_eq(norm + 1, length, "dev")) {
		const struct vfs_ns_publication *pub;

		if (rel[0] == '\0') {
			return 0;
		}
		pub = vfs_pub_find(rel);
		if (pub == (const struct vfs_ns_publication *)0) {
			return -KOS_ENOENT;
		}
		return pub->flags == 0u ? -KOS_ENOTDIR : 0; /* an object, or a group */
	}
	return -KOS_ENOENT;
}

/* --- nucleus setup -------------------------------------------------------- */

/** Bootstrap-to-ready latch; set only after ROMFS and namespace setup. */
static uint8_t vfs_ready;

/**
 * Initialize ROMFS, the channel cursor and CWD pool, and the publication
 * table. Return the ROMFS error without publishing readiness.
 */
int vfs_init(void)
{
	int result = kos_romfs_init();

	if (result != 0) {
		return result;
	}
	vfs_ns_reset();
	vfs_ready = 1u;
	return 0;
}

/** Return bootstrap or ready phase from the readiness latch. */
uint8_t vfs_phase(void)
{
	return (vfs_ready != 0u) ? VFS_PHASE_READY : VFS_PHASE_BOOTSTRAP;
}

/** Forget every publication and the filesystem endpoint. */
void vfs_ns_reset(void)
{
	vfs_ns_pub_count = 0;
	vfs_ns_fs_endpoint = 0;
}
