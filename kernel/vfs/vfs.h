/*
 * KonaOS kernel VFS internal interface (kernel-private). This header is never
 * visible to drivers or applications. It owns: - binding: a path resolves to
 * an (endpoint, object) and bind publishes it as a channel row of the
 * channel-call core (kernel/ipc/ipc_core.h), whose tag is the handle; release
 * and the process-exit sweep retire rows; - the per-process CWD pool: one
 * canonical path per active process; - the nucleus workspace the syscall
 * bodies use for pathname scratch and result staging; - the one path
 * normalizer; - the namespace operations (NS_ENUM, NS_OP, CHDIR). The root
 * router (kernel/vfs/router.c) routes to three static providers. No call
 * passes through the VFS: a client calls its channel with RST 20h.
 * Gate-stack discipline: syscall paths run on the shared common gate stack,
 * so no function here declares an automatic object larger than 32 bytes.
 * Pathname scratch space is the static fixed-core workspace owned by
 * kernel/vfs.
 */

#ifndef KONAOS_KERNEL_VFS_H
#define KONAOS_KERNEL_VFS_H

#include "kos/types.h"
#include "kos/fs.h"
#include "kos/object.h"
#include "romfs.h"
#include "driver.h"
#include "kernel/ipc/ipc_core.h"

/* --- lifecycle -------------------------------------------------------- */

#define VFS_PHASE_BOOTSTRAP 0u /* vfs_init() still running             */
#define VFS_PHASE_READY     1u /* the providers are live               */

/**
 * Initialize ROMFS first, then reset handle/CWD and publication state, install
 * in-process FILE endpoint. Return first error or 0; publish ready only on
 * complete success. One-time boot call; partial initialized tables persist on
 * refusal, no rollback/repeat endpoint cleanup.
 */
int vfs_init(void);
/**
 * Return READY only after successful vfs_init publication; otherwise
 * BOOTSTRAP. No initialization work or failure is performed.
 */
uint8_t vfs_phase(void);

/* --- nucleus VFS workspace ---------------------------------------------
 *
 * One 512-byte static workspace, owned by kernel/vfs/ and kernel-private
 * (never visible to modules or applications).  It has two mutually
 * exclusive views:
 *
 *   path view      four 128-byte slots, in this order:
 *                    slot 0  copy-in A     caller path (NUL-terminated)
 *                    slot 1  normalized A  canonical path
 *                    slot 2  copy-in B     rename target only
 *                    slot 3  normalized B  rename target only
 *   staging view   all 512 bytes; result assembly for the gate.
 *
 * Which operation uses which view:
 *   BIND NS_ENUM CHDIR CALL(ns op)   path view (0 -> 1, 2 -> 3)
 *   GETCWD                           path view (slot 1), then staging
 *   a CALL carrying file data        the descriptor copies (no view)
 *
 * Execution is single-tasking, the gate is not re-entrant and no ISR
 * touches VFS, so the two views are never live at once. */
#define VFS_WORKSPACE_SIZE 512u
#define VFS_PATH_SLOT_SIZE 128u
#define VFS_PATH_SLOTS     4u

/**
 * VFS-owned 512-byte serialized scratch. Four path slots alias the full
 * staging view; borrowed pointers expire when view is reused.
 */
extern uint8_t vfs_workspace[VFS_WORKSPACE_SIZE];

/**
 * Full shared 512-byte staging view; aliases every path slot. Caller
 * serializes view lifetime and does not retain path pointers across reuse.
 */
#define VFS_WS_STAGING ((uint8_t *)vfs_workspace)
/**
 * Borrow 128-byte path slot n from shared workspace; caller provides 0..3 and
 * owns PATH view. No index check; aliases staging.
 */
#define VFS_WS_SLOT(n) ((char *)&vfs_workspace[(n) * VFS_PATH_SLOT_SIZE])
#define VFS_WS_IN_A    VFS_WS_SLOT(0u)
#define VFS_WS_NORM_A  VFS_WS_SLOT(1u)
#define VFS_WS_IN_B    VFS_WS_SLOT(2u)
#define VFS_WS_NORM_B  VFS_WS_SLOT(3u)

#if defined(__SDCC)
_Static_assert(VFS_PATH_SLOTS * VFS_PATH_SLOT_SIZE == VFS_WORKSPACE_SIZE,
	       "the VFS workspace views must exactly tile the buffer");
#endif

/*
 * View guard: the debug/acceptance builds (KOS_VFS_WS_GUARD=1) fault on a
 * path-view / staging-view overlap; production compiles it out.
 */
#ifndef KOS_VFS_WS_GUARD
#define KOS_VFS_WS_GUARD 0
#endif

#define VFS_WS_VIEW_PATH 1u
#define VFS_WS_VIEW_DATA 2u

#if KOS_VFS_WS_GUARD
/**
 * Optional diagnostic view byte:0 free, otherwise PATH/DATA. Same-view entry
 * is allowed; this is not a recursive reference count or lock.
 */
extern uint8_t vfs_ws_view; /* 0 free, else the active view */
/**
 * Fatal workspace-view overlap diagnostic under KOS_VFS_WS_GUARD; panic never
 * returns. Shared view byte is guard state, not a recursive lock.
 */
void vfs_ws_fault(void);    /* never returns */

/**
 * Optional workspace diagnostic: fault only when a different nonzero view owns
 * storage, then publish view. Disabled form evaluates view and has no state
 * effect; same-view entries are not counted. Supply a side-effect-free view
 * expression; enabled expansion can evaluate it repeatedly. A nested same-view
 * leave clears owner, so callers must serialize the whole live pointer
 * lifetime.
 */
#define vfs_ws_enter(view) \
	do { \
		if (vfs_ws_view != 0u && vfs_ws_view != (view)) { \
			vfs_ws_fault(); \
		} \
		vfs_ws_view = (view); \
	} while (0)
/**
 * Optional workspace diagnostic: clear ownership only if current view equals
 * supplied view. Disabled form evaluates view only. Caller must not retain
 * borrowed workspace data after release.
 */
#define vfs_ws_leave(view) \
	do { \
		if (vfs_ws_view == (view)) { \
			vfs_ws_view = 0u; \
		} \
	} while (0)
#else
/**
 * Optional workspace diagnostic: fault only when a different nonzero view owns
 * storage, then publish view. Disabled form evaluates view and has no state
 * effect; same-view entries are not counted. Supply a side-effect-free view
 * expression; enabled expansion can evaluate it repeatedly. A nested same-view
 * leave clears owner, so callers must serialize the whole live pointer
 * lifetime.
 */
#define vfs_ws_enter(view) ((void)(view))
/**
 * Optional workspace diagnostic: clear ownership only if current view equals
 * supplied view. Disabled form evaluates view only. Caller must not retain
 * borrowed workspace data after release.
 */
#define vfs_ws_leave(view) ((void)(view))
#endif

/* --- path normalizer --------------------------------------------------- */

/**
 * Normalize borrowed NUL-terminated path against absolute canonical base into
 * distinct writable out. Preserve case, collapse separators/dot, clamp parent
 * at root. Return 0 or EINVAL for tested null/base/path/component/capacity
 * refusals; partial output remains. out must not overlap base or path. Caller
 * provides capacity for separator and NUL: component guard counts one byte
 * although nonroot append uses two, so it does not reject every one-byte-short
 * buffer. Serialized caller workspace owns lifetime; no allocation.
 */
int vfs_path_normalize_at(const char *base, const char *path, char *out,
			  uint16_t out_size);

/* --- channels (kernel/vfs/handles.c) ----------------------------------- */

/**
 * An opened object: the endpoint serving it, its instance, its protocol type
 * and the provider's file kind (ROMFS: ROMFS_FLAG_*; 0 elsewhere).
 */
struct vfs_open {
	uint8_t endpoint;
	uint8_t object;
	uint8_t type;
	uint8_t kind;
};

/** Reset the channel cursor and the CWD pool at VFS initialization. */
void vfs_channels_init(void);

/**
 * Publish a channel row for pid naming (endpoint, object), with
 * IPC_CH_EXCLUSIVE in exclusive for an exclusive bind. The row is the first
 * free one at or after the allocation cursor (wrapping), the cursor moves
 * past it, and its tag takes the next generation (1-7). Return the handle
 * (the new tag) or -KOS_EMFILE when no row is free.
 */
int vfs_channel_bind(uint8_t pid, uint8_t endpoint, uint8_t object,
		     uint8_t exclusive);

/**
 * Refuse an exclusive bind (exclusive nonzero) while another live row holds
 * (endpoint, object) exclusively. Ordinary binds never conflict: they
 * coexist with an exclusive holder, and the device gates what only the
 * holder may do. Return 0 or -KOS_EBUSY.
 */
int vfs_channel_conflict(uint8_t endpoint, uint8_t object, uint8_t exclusive);

/**
 * Return pid's live row for handle (the three compares of the channel call:
 * row in range, tag equal, owner equal), or NULL.
 */
struct ipc_chan_row *vfs_channel_find(uint8_t pid, uint8_t handle);

/**
 * Release one live row: set the owner free and keep the tag; drop the event
 * registrations keyed by (owner, handle) and, when there were any, send the
 * endpoint KOS_OP_SUBSCRIBE with DE = 0 (unsubscribe) for the object; then
 * send KOS_OP_RELEASE (C = object, DE = 1 for an exclusive row, else 0) when
 * the endpoint declares MOD_EP_RELEASE and the row was exclusive or no other
 * live row names the same (endpoint, object). Return provider status after retirement.
 * Nonzero preserve is restricted to checked exclusive VIDEO yield
 * and sends DE=2. Normal unbind and process exit always use preserve=0.
 */
int vfs_channel_release(struct ipc_chan_row *row, uint8_t preserve);

/**
 * Free a row bind published moments ago whose exclusive acquisition the
 * endpoint refused: no provider call, nothing subscribed yet.
 */
void vfs_channel_withdraw(uint8_t handle);

/**
 * Send KOS_OP_RELEASE for an opened object that no channel names (a bind or
 * exec that failed after OPEN, or exec's own source), when its endpoint
 * declares release.
 */
void vfs_object_release(uint8_t endpoint, uint8_t object);

/**
 * Start pid's namespace state: inherit the parent's CWD (or "/"), copy the
 * borrowed canonical origin when present, then bind the standard channels.
 * Write their handles (0 when absent) to
 * std[0] (output) and std[1] (input). The child's standard rows name the
 * parent's standard objects, or selected device publications for the kernel
 * launcher. Return 0 or -KOS_ENOSPC (CWD pool full). A repeat start keeps
 * the existing state and reports the existing standard handles.
 */
int vfs_process_start(uint8_t pid, uint8_t parent_pid, uint8_t *std,
		      const char *origin);

/** Copy the running process's origin to the checked EXEC_ORIGIN block. */
int vfs_origin_query(uint16_t block);

/**
 * Release every row pid owns (vfs_channel_release), its remaining event
 * rows and its CWD and origin slot.
 */
void vfs_process_exit(uint8_t pid);

/** Return the device or FILE type, including the private VIDEO drawing row.
 * A guard or unmatched object returns zero. */
uint8_t vfs_channel_type(uint8_t endpoint, uint8_t object);

/** Validate a live caller tag and apply one pathless BIND request. */
int vfs_channel_control(uint8_t pid, uint16_t flags);

/** Return pid's canonical CWD, or "/" when it has none. */
const char *vfs_cwd_for(uint8_t pid);

/**
 * Store a canonical CWD for the running process. Return 0 or -KOS_EINVAL
 * when it owns no CWD slot.
 */
int vfs_cwd_store(const char *norm);

/* --- the root router and the static providers -------------------------
 *
 * Architecture 4.9 and 4.10: the VFS owns the global root `/` and routes a
 * normalized global path, ASCII case-insensitively, by its first component
 * to exactly three static providers: /fs -> the build's filesystem driver
 * endpoint (the host-built `/fs` publication; a build with no filesystem
 * driver is ENODEV); /system -> the ROMFS FILE endpoint (IPC_EP_ROMFS, in
 * the loader CODE group); /dev -> the host-built publication table the
 * resident loader installs. There is no mount table, no provider
 * registration and no root merge; a provider owns everything below its root.
 */

/*
 * Publication table capacity: the production build declares eight roles
 * (input/keyboard, input/mouse, video, serial/0, ioc, timer, sound),
 * which expand to ten rows with the grouping entries (/input, /serial).
 * Sixteen leaves room for the game controllers' three rows (/input/joy,
 * /input/joy/0, /input/joy/1) and an acceptance set's synthetic names. The
 * loader refuses a set that overflows the table; tools/modpack.py
 * NS_TABLE_ROWS is the packer's copy.
 */
#define VFS_NS_PUB_MAX 16u

/*
 * Publication name field: "/input/keyboard" is the longest role above, so the
 * table stores the flat provider-relative names in 16 bytes.
 */
#define VFS_NS_NAME_MAX 16u

/* The `/fs` provider root. */
#define VFS_NS_FS_ROOT "/fs"

/**
 * Kernel-private boot-lifetime publication row: bounded copied path, protocol
 * type, endpoint/object and container flag. Containers have zero
 * type/endpoint/object; count bounds initialized rows. No application ABI
 * ownership.
 */
struct vfs_ns_publication {
	char    name[VFS_NS_NAME_MAX]; /* provider-relative, e.g. "/video" */
	uint8_t type;                  /* KOS_TYPE_*, 0 on a container       */
	uint8_t number;                /* endpoint number, 0 on a container  */
	uint8_t object;                /* provider object identity           */
	uint8_t flags;                 /* KOS_NS_ENTRY_CONTAINER on a grouping row */
};

/**
 * Clear publication count and selected filesystem endpoint; stale row bytes
 * remain outside count. Bootstrap-only reset, no driver release or handle
 * teardown.
 */
void vfs_ns_reset(void);

/**
 * Validate printable absolute bounded name/type/nonzero number. Special exact
 * FS /fs object 0 selects filesystem endpoint (duplicate EEXIST); other names
 * synthesize missing parent containers then append leaf. Return 0, EINVAL,
 * EEXIST or ENOSPC; prior synthesized rows persist on later refusal. Boot owns
 * permanent copied rows; no endpoint existence or canonical-component
 * validation.
 */
int vfs_ns_install_publication(const char *name, uint8_t type, uint8_t number,
			       uint8_t object);

/**
 * Return noncontainer published endpoint for borrowed rel,0 absent/container.
 * Input lifetime only call; no provider lookup or ownership transfer.
 */
uint8_t vfs_ns_publication_endpoint(const char *rel);

/**
 * Resolve canonical absolute norm to an opened object: /dev names a
 * publication (flags: KOS_BIND_EXCLUSIVE only), /system and /fs files are
 * opened with a KFS_OP_OPEN peer call (flags: KFS_O_*). Provider roots and
 * grouping names are EISDIR, an unknown root or name ENOENT, an absent
 * endpoint ENODEV. The caller owns the opened object: it binds a channel to
 * it or releases it (vfs_object_release).
 */
int vfs_ns_open(const char *norm, uint16_t flags, struct vfs_open *out);

/**
 * Open norm and publish a channel for pid: the exclusivity check, the row,
 * then the device acquisition for an exclusive bind (KOS_OP_ACQUIRE), so a
 * full table refuses before any provider call. Return the handle and write
 * type, or a negative errno with the opened object released.
 */
int vfs_ns_bind(uint8_t pid, const char *norm, uint16_t flags, uint8_t *type);

/** Release pid's live channel handle; EINVAL for any other handle. */
int vfs_ns_unbind(uint8_t pid, uint8_t handle);

/**
 * Enumerate the children of canonical norm into the caller's buffer at
 * out (out_size bytes, struct kos_ns_entry records). cookie and count are
 * in/out. Return 0 or a negative errno; completed records persist.
 */
int vfs_ns_enum(uint8_t bank, const char *norm, uint16_t *cookie,
		uint16_t out, uint16_t out_size, uint16_t *count);

/**
 * Run namespace operation op (KFS_OP_MKDIR..KFS_OP_STAT) on canonical norm
 * (and norm_b for RENAME). STAT writes a struct kfs_stat to st. /system
 * answers STAT and refuses every mutation with EROFS; /fs forwards to the
 * filesystem endpoint; /dev and the root are ENOTSUP for mutations.
 */
int vfs_ns_op(uint8_t op, const char *norm, const char *norm_b,
	      struct kfs_stat *st);

/**
 * Decide whether canonical norm names a directory the CWD may hold. Return 0
 * and set *ok, or a negative errno (ENOENT, ENOTDIR, ENODEV).
 */
int vfs_ns_dir_check(const char *norm, uint8_t *ok);

/* --- shared helpers -------------------------------------------------------
 * The providers share the component helpers, the publication lookup and the
 * enumeration emitter.
 */

/**
 * Fold ASCII lowercase byte to uppercase, preserving all other byte values; no
 * locale or state.
 */
uint8_t vfs_fold(uint8_t c);
/**
 * Compare length-byte borrowed span p to exactly length bytes of
 * NUL-terminated word with ASCII case folding. Return 1 equal else 0;
 * word[length] must be readable.
 */
uint8_t vfs_component_eq(const char *p, uint16_t length, const char *word);
/**
 * Return length to first slash or NUL in borrowed readable path fragment; no
 * bound is imposed here.
 */
uint16_t vfs_component_length(const char *p);
/**
 * Return whether borrowed normalized norm equals root case-insensitively or
 * has slash immediately after it. Inputs are canonical NUL-terminated paths;
 * no ownership/mapping change.
 */
uint8_t vfs_path_under(const char *norm, const char *root);

/**
 * Return borrowed permanent publication row matching NUL-terminated rel with
 * ASCII folding, or NULL. Serialized table count bounds scan; caller supplies
 * nonnull readable name. No provider/mapping mutation.
 */
const struct vfs_ns_publication *vfs_pub_find(const char *rel);

/**
 * Resolve /dev-relative rel to its publication's (endpoint, object, type).
 * Return 0, EINVAL for flags other than KOS_BIND_EXCLUSIVE, EISDIR for the
 * root or a grouping name, ENOENT when absent, or ENOTSUP for an exclusive
 * bind of an endpoint that declares no release.
 */
int vfs_device_open(const char *rel, uint16_t flags, struct vfs_open *out);

/**
 * Enumerate immediate publication children of borrowed rel into caller map.
 * cookie/count are nonnull in/out; caller bounds output and initializes count.
 * Return 0 or EFAULT; completed records/count/cookie persist on failure.
 * Cookie is publication cursor and may repeat a scan of trailing nonchildren.
 */
int vfs_enum_device(uint8_t bank, const char *rel, uint16_t *cookie,
		    uint16_t out, uint16_t out_size, uint16_t *count);
/**
 * VFS-owned publication count reset at bootstrap and advanced on append; prior
 * rows remain on later installation failure.
 */
extern uint8_t vfs_ns_pub_count;

/** Boot publication-selected filesystem driver endpoint; 0 means unavailable. */
extern uint8_t vfs_ns_fs_endpoint;

/**
 * Open /fs-relative rel (a file) on the filesystem endpoint with flags
 * (KFS_O_*). Return 0 with out filled, or a negative errno.
 */
int vfs_fs_open(const char *rel, uint16_t flags, struct vfs_open *out);

/**
 * Forward namespace operation op on /fs-relative paths rel and rel_b to the
 * filesystem endpoint; STAT writes st. Return the provider's status.
 */
int vfs_fs_op(uint8_t op, const char *rel, const char *rel_b,
	      struct kfs_stat *st);

/**
 * Enumerate /fs-relative rel through the filesystem endpoint into the
 * caller's buffer. Return 0 or a negative errno.
 */
int vfs_enum_fs(const char *rel, uint16_t *cookie, uint16_t out,
		uint16_t out_size, uint16_t *count);

/**
 * Enumerate the flat ROMFS directory into the caller's buffer. Return 0 or a
 * negative errno.
 */
int vfs_enum_romfs(uint8_t bank, uint16_t *cookie, uint16_t out,
		   uint16_t out_size, uint16_t *count);

/**
 * Describe /system-relative rel ("" for the root) in st. Return 0, EINVAL,
 * ENOENT or EBUSY.
 */
int vfs_romfs_stat(const char *rel, struct kfs_stat *st);

/** Return whether enumeration slot index still fits in out_size bytes. */
uint8_t vfs_room(uint16_t slot, uint16_t out_size);
/**
 * Write one struct kos_ns_entry for name (name_length bytes) at slot of the
 * caller's out buffer. Return 0 or EINVAL for a bad name length.
 */
int vfs_emit(uint8_t bank, uint16_t out, uint16_t slot, const char *name,
	     uint16_t name_length, uint8_t type, uint8_t flags);

#endif /* KONAOS_KERNEL_VFS_H */
