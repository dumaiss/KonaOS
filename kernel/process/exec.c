/*
 * KonaOS format-4 validation and process loading.
 *
 * process_prepare opens the executable as a kernel-held (endpoint, object)
 * through the VFS - the same resolution and KFS_OP_OPEN peer call a bind
 * makes, without a channel - and validates the header and segment table
 * before allocating its slot, CWD, standard channels and seven primary
 * pages. It installs page-zero vectors and startup data, loads the image and
 * BSS, then segment objects and CODE views. Every read is a READ request to
 * the file's endpoint through the trusted nucleus entry (kos_ipc_call_pages)
 * whose buffer names physical pages - the child's, a segment's or the
 * loader's own - at most 4096 bytes each, seeking only between
 * nonconsecutive reads. The object is released (KOS_OP_RELEASE) on success
 * and on every failure after the open; normal load failures also release
 * views, objects and pages. The child becomes RUNNING only through the
 * common launch gate. Loader metadata stays in the selected VFS view.
 */

#include "kernel/syscall/rt.h"
#include "process.h"
#include "kos/errno.h"
#include "kos/syscall.h"
#include "kos/object.h"
#include "kos/protocol.h"
#include "kernel/romfs/placement.h"
#include "kernel/ipc/ipc.h"
#include "kernel/syscall/diag.h"
#include "kernel/syscall/xmem.h"
#include "kernel.h"
#include "kernel/vfs/vfs.h"
#include "kernel/vfs/nucleus_policy.h"
#include "kernel/memory/pages.h"
#include "kernel/memory/view.h"
#define EXEC_BOARD EXE_BOARD_ZEPHYR80
/**
 * Serialized loader VFS header scratch, stable for the whole load.
 * Never pass its pointer to a callee that evicts the active VFS view; copy cross-
 * set inputs to stack first.
 */
static struct exe_header exe_pending_header;

/**
 * Serialized loader VFS segment rows, bounded by EXE_MAX_SEGMENTS and
 * retained through validation/load. exe_clash consults this exact storage;
 * rows are not reentrant or independent caller state.
 */
static struct exe_segment exe_pending_segments[EXE_MAX_SEGMENTS];

#if defined(__SDCC)
_Static_assert(sizeof(exe_pending_segments) <= 256u,
	       "the segment table must stay small enough for loader data");
#endif

/* --- format validation ------------------------------------------------ */

/**
 * Validate four borrowed zone bytes and return their occupied logical-page
 * bitmap. Bit 0 signals invalid use/count/bounds or overlap; valid zones
 * cover only pages 1..6. No state change; zones must be nonnull and readable.
 */
static uint8_t exe_zone_pages(const uint8_t *zones)
{
	uint8_t used = 0u;
	uint8_t i;

	for (i = 0u; i < EXE_ZONES_MAX; ++i) {
		uint8_t byte = zones[i];
		uint8_t first = EXE_ZONE_FIRST(byte);
		uint8_t count = EXE_ZONE_COUNT(byte);
		uint8_t use = EXE_ZONE_USE(byte);
		uint8_t bits = 0u;

		if (byte == 0u) {
			continue;
		}
		if ((use != EXE_ZONE_USE_DATA && use != EXE_ZONE_USE_CODE) ||
		    first == 0u || count == 0u || (uint8_t)(first + count) > 7u) {
			return 1u;
		}
		while (count-- != 0u) {
			bits = (uint8_t)((bits << 1) | 1u);
		}
		bits = (uint8_t)(bits << first);
		if ((used & bits) != 0u) {
			return 1u;
		}
		used = (uint8_t)(used | bits);
	}
	return used;
}

/**
 * Test one already bounded file extent against header, primary payload, table
 * and first rows segment payloads. Identity of the offset field suppresses
 * self-comparison; zero-sized extents do not clash. exe_pending_segments must
 * contain the rows being validated; no allocation or mutation.
 */
static uint8_t exe_clash(const struct exe_header *header, const uint32_t *at,
			 uint16_t size, uint8_t rows)
{
	static const uint32_t header_at = 0u;
	const uint32_t *other;
	uint16_t other_size;
	uint8_t i;

	for (i = 0u; i < (uint8_t)(rows + 3u); ++i) {
		if (i == 0u) {
			other = &header_at;
			other_size = EXE_HEADER_SIZE;
		} else if (i == 1u) {
			other = &header->primary_payload_offset;
			other_size = header->image_size;
		} else if (i == 2u) {
			other = &header->segment_table_offset;
			other_size = (uint16_t)((uint16_t)header->segment_count *
						EXE_SEGMENT_ENTRY_SIZE);
		} else {
			other = &exe_pending_segments[i - 3u].payload_offset;
			other_size = exe_pending_segments[i - 3u].image_size;
		}
		if (other != at && size != 0u && other_size != 0u &&
		    *at < *other + other_size && *other < *at + size) {
			return 1u;
		}
	}
	return 0u;
}

/**
 * Validate format-4/ABI-4 metadata before any child allocation. Return
 * the first EXE_EXEC_ERR_* refusal; null header yields ARG, out may be null.
 * On success optionally publish geometry, without changing the header. Input
 * and pending segment scratch belong to the serialized loader; no mapping or
 * IFF transition occurs locally.
 *
 * Implementation walkthrough:
 * 1. Validate identity, versions, board and scalar header limits before deriving
 * extents.
 * 2. Check table/payload extents and overlap in 32 bits before geometry
 * arithmetic.
 * 3. Derive stack/image/BSS fit below common, rejecting subtraction underflow
 * first.
 * 4. Reject malformed zones and stack/entry collisions so permanent execution
 * remains
 * visible.
 * 5. Publish optional geometry only after every check; refusal leaves output
 * untouched.
 */
int exe_validate_header(const struct exe_header *header, uint32_t file_size,
			struct exe_geometry *out)
{
	uint32_t end;
	uint16_t stack_base;
	uint16_t room;
	uint8_t pages;
	uint8_t page;

	/* Phase 1: Validate identity, versions, board and scalar header limits before
	 * deriving extents.
	 */
	if (header == (const struct exe_header *)0) {
		return EXE_EXEC_ERR_ARG;
	}
	if (header->magic[0] != EXE_MAGIC_0 ||
	    header->magic[1] != EXE_MAGIC_1 ||
	    header->magic[2] != EXE_MAGIC_2 ||
	    header->magic[3] != EXE_MAGIC_3) {
		return EXE_EXEC_ERR_MAGIC;
	}
	if (header->format_version != EXE_FORMAT_VERSION) {
		return EXE_EXEC_ERR_FORMAT;
	}
	if (header->abi_version != EXE_ABI_VERSION) {
		return EXE_EXEC_ERR_ABI;
	}
	if (header->flags != EXE_FLAG_NONE) {
		return EXE_EXEC_ERR_FLAGS;
	}
	if (header->board != EXEC_BOARD) {
		return EXE_EXEC_ERR_BOARD;
	}
	if (header->header_size != EXE_HEADER_SIZE ||
	    header->reserved != 0u) {
		return EXE_EXEC_ERR_HEADER;
	}
	if (header->image_size == 0) {
		return EXE_EXEC_ERR_IMAGE;
	}
	if (file_size != header->file_size) {
		return EXE_EXEC_ERR_FILESIZE;
	}
	if (header->entry_offset >= header->image_size) {
		return EXE_EXEC_ERR_ENTRY;
	}
	if (header->stack_size < EXE_MIN_STACK_SIZE) {
		return EXE_EXEC_ERR_STACK;
	}
	if (header->segment_count > EXE_MAX_SEGMENTS ||
	    header->total_segment_pages > EXE_MAX_SEGMENT_PAGES) {
		return EXE_EXEC_ERR_SEG_SLOTS;
	}

	/* Phase 2: Check table/payload extents and overlap in 32 bits before geometry
	 * arithmetic.
	 */
	end = header->segment_table_offset +
	      (uint16_t)((uint16_t)header->segment_count *
			 EXE_SEGMENT_ENTRY_SIZE);
	if (end < header->segment_table_offset || end > file_size) {
		return EXE_EXEC_ERR_SEG_TABLE;
	}
	end = header->primary_payload_offset + header->image_size;
	if (end < header->primary_payload_offset || end > file_size ||
	    header->primary_payload_offset < EXE_HEADER_SIZE) {
		return EXE_EXEC_ERR_FILESIZE;
	}
	if (exe_clash(header, &header->segment_table_offset,
		      (uint16_t)((uint16_t)header->segment_count *
				 EXE_SEGMENT_ENTRY_SIZE), 0u) != 0u) {
		return EXE_EXEC_ERR_SEG_TABLE;
	}
	/*
	 * Stack is [stack_top-stack_size, stack_top), above 0100h;
	 * image and BSS occupy the lower permanent range.
	 */
	/* Phase 3: Derive stack/image/BSS fit below common, rejecting subtraction
	 * underflow first.
	 */
	if (header->stack_top > EXE_STACK_TOP) {
		return EXE_EXEC_ERR_STACK;
	}
	if (header->stack_size > header->stack_top ||
	    (uint16_t)(header->stack_top - header->stack_size) <
		    EXE_LOAD_BASE) {
		return EXE_EXEC_ERR_COLLISION;
	}
	stack_base = (uint16_t)(header->stack_top - header->stack_size);
	room = (uint16_t)(stack_base - EXE_LOAD_BASE);
	if (header->image_size > room) {
		return EXE_EXEC_ERR_IMAGE_END;
	}
	if (header->bss_size > (uint16_t)(room - header->image_size)) {
		return EXE_EXEC_ERR_BSS_END;
	}

	/* Phase 4: Reject malformed zones and stack/entry collisions so permanent
	 * execution remains visible.
	 */
	pages = exe_zone_pages(header->zones);
	if ((pages & 1u) != 0u) {
		return EXE_EXEC_ERR_ZONE;
	}
	for (page = (uint8_t)(stack_base >> 13);
	     page <= (uint8_t)((uint16_t)(header->stack_top - 1u) >> 13);
	     ++page) {
		if ((pages & (uint8_t)(1u << page)) != 0u) {
			return EXE_EXEC_ERR_ZONE;
		}
	}
	if ((pages & (uint8_t)(1u << (uint8_t)((EXE_LOAD_BASE +
						 header->entry_offset) >>
						13))) != 0u) {
		return EXE_EXEC_ERR_ENTRY;
	}

	/* Phase 5: Publish optional geometry only after every check; refusal leaves
	 * output untouched.
	 */
	if (out != (struct exe_geometry *)0) {
		out->image_size = header->image_size;
		out->bss_size = header->bss_size;
		out->entry = (uint16_t)(EXE_LOAD_BASE + header->entry_offset);
		out->stack_size = header->stack_size;
		out->stack_base = stack_base;
		out->stack_top = header->stack_top;
	}
	return EXE_EXEC_OK;
}

/**
 * Validate sequential ids, kinds, payload bounds/disjointness and zone/link
 * placement, then reconcile total rounded page demand. header must have
 * passed header validation; rows must be readable for segment_count and agree
 * with exe_pending_segments used by exe_clash. Return first granular
 * EXE_EXEC_ERR_* or OK. No output mutation or allocation.
 *
 * Implementation walkthrough:
 * 1. Validate each sequential segment identity/kind before interpreting its
 * payload
 * and zone.
 * 2. Reject malformed or overlapping extents using already loaded prior table
 * rows.
 * 3. Separate unbound DATA blobs from zone-bound rows with matching
 * kind/base/capacity.
 * 4. Accumulate rounded page demand, then compare declared total after the last
 * row.
 */
int exe_validate_segments(const struct exe_header *header,
			  const struct exe_segment *rows)
{
	const struct exe_segment *row = rows;
	uint32_t end;
	uint16_t size;
	uint8_t total = 0u;
	uint8_t byte;
	uint8_t i;

	/* Phase 1: Validate each sequential segment identity/kind before interpreting its
	 * payload and zone.
	 */
	for (i = 0u; i < header->segment_count; ++i, ++row) {
		if (row->id != (uint8_t)(i + 1u)) {
			return EXE_EXEC_ERR_SEGMENT;
		}
		if (row->kind != EXE_SEG_KIND_CODE &&
		    row->kind != EXE_SEG_KIND_DATA) {
			return EXE_EXEC_ERR_SEG_KIND;
		}

		/* Phase 2: Reject malformed or overlapping extents using already loaded prior
		 * table rows.
		 */
		end = row->payload_offset + row->image_size;
		if (row->image_size == 0u || row->flags != 0u ||
		    row->reserved != 0u ||
		    row->bss_size > (uint16_t)(EXE_SEG_MAX_BYTES -
					       row->image_size) ||
		    end < row->payload_offset || end > header->file_size ||
		    exe_clash(header, &row->payload_offset, row->image_size,
			      i) != 0u) {
			return EXE_EXEC_ERR_SEGMENT;
		}
		size = (uint16_t)(row->image_size + row->bss_size);

		/* Phase 3: Separate unbound DATA blobs from zone-bound rows with matching
		 * kind/base/capacity.
		 */
		if (row->zone == 0u) {
			if (row->kind != EXE_SEG_KIND_DATA ||
			    row->link_base != 0u) {
				return EXE_EXEC_ERR_SEGMENT;
			}
		} else {
			if (row->zone > EXE_ZONES_MAX) {
				return EXE_EXEC_ERR_ZONE;
			}
			byte = header->zones[row->zone - 1u];
			if (EXE_ZONE_USE(byte) !=
			    ((row->kind == EXE_SEG_KIND_CODE)
			     ? EXE_ZONE_USE_CODE : EXE_ZONE_USE_DATA)) {
				return EXE_EXEC_ERR_ZONE;
			}
			if (row->link_base !=
				    (uint16_t)((uint16_t)EXE_ZONE_FIRST(byte)
					       << 13) ||
			    size > (uint16_t)((uint16_t)EXE_ZONE_COUNT(byte)
					      << 13)) {
				return EXE_EXEC_ERR_SEGMENT;
			}
		}
		/* Phase 4: Accumulate rounded page demand, then compare declared total after the
		 * last row.
		 */
		total = (uint8_t)(total + (uint8_t)(size >> 13) +
				  (uint8_t)((size & 0x1FFFu) != 0u));
	}
	return (total == header->total_segment_pages) ? EXE_EXEC_OK
						     : EXE_EXEC_ERR_SEG_SLOTS;
}


/**
 * Fill msg for one request to the program's object: op, C = object, no
 * argument words, no buffer.
 */
static void exec_msg(const struct vfs_open *src, struct kos_ipc_msg *msg, uint8_t op)
{
	msg->op = op;
	msg->object = src->object;
	msg->de = 0u;
	msg->hl = 0u;
	msg->buffer = 0u;
	msg->word = 0u;
}

/**
 * Read the open file's size from its META record (struct kfs_stat, copied
 * by the provider into this stack buffer). Return 0 with *size, or the
 * provider's negative status.
 */
static int exec_file_size(const struct vfs_open *src, uint32_t *size)
{
	struct kos_ipc_msg msg;
	struct kfs_stat st;
	int result;

	exec_msg(src, &msg, KFILE_OP_META);
	msg.buffer = (uint16_t)&st;
	msg.word = IPC_BUF_WORD(IPC_DIR_OUT, sizeof(st));
	result = kos_ipc_call(src->endpoint, &msg);
	if (result < 0) {
		return result;
	}
	*size = st.size;
	return 0;
}

/**
 * Seek the open file to an absolute offset: SEEK with a five-byte IN buffer
 * (KFS_SEEK_SET, then the offset little-endian). Return the provider's
 * status; exec_pos is the caller's.
 */
static int exec_seek(const struct vfs_open *src, uint32_t offset)
{
	struct kos_ipc_msg msg;
	uint8_t request[5];
	int result;

	request[0] = KFS_SEEK_SET;
	request[1] = (uint8_t)offset;
	request[2] = (uint8_t)(offset >> 8);
	request[3] = (uint8_t)(offset >> 16);
	request[4] = (uint8_t)(offset >> 24);
	exec_msg(src, &msg, KFILE_OP_SEEK);
	msg.buffer = (uint16_t)request;
	msg.word = IPC_BUF_WORD(IPC_DIR_IN, sizeof(request));
	result = kos_ipc_call(src->endpoint, &msg);
	return result < 0 ? result : 0;
}

/*
 * The open file's position after the last read: a read that continues there
 * takes no seek. Unknown until the header is read.
 */
#define EXEC_POS_UNKNOWN 0xFFFFFFFFul
/**
 * Serialized file position after the last requested read; EXEC_POS_UNKNOWN
 * forces the first seek. A failed read aborts the load, and the next header
 * read resets it.
 */
static uint32_t exec_pos;

/** One admitted source, serialized with the header, table and logical position. */
static uint32_t exec_base;
static uint32_t exec_limit;

static int exec_payload(const struct vfs_open *src, uint32_t offset,
			const uint8_t *map, uint16_t addr, uint16_t length);

/**
 * Reset exec_pos to unknown, then read the fixed header into VFS loader
 * scratch. Convert a short read to FILESIZE; propagate other results.
 */
static int exec_read_header(const struct vfs_open *src)
{
	int result;

	exec_pos = EXEC_POS_UNKNOWN;
	result = exec_payload(src, 0u, (const uint8_t *)0,
			      (uint16_t)&exe_pending_header, EXE_HEADER_SIZE);
	return (result == EXE_EXEC_ERR_READ) ? EXE_EXEC_ERR_FILESIZE : result;
}

/* `length` bytes at `offset` into the loader's own `dst`. */
#define exec_stream(src, offset, dst, length) \
	exec_payload((src), (offset), (const uint8_t *)0, (uint16_t)(dst), \
		     (length))

/**
 * Read the declared segment table into serialized VFS loader scratch when
 * nonempty, then validate all rows. Header has passed validation; return read
 * or row error unchanged. No process resources are acquired.
 */
static int exec_read_segments(const struct vfs_open *src,
			      const struct exe_header *header)
{
	int result;

	if (header->segment_count != 0u) {
		result = exec_stream(src, header->segment_table_offset,
				     (uint8_t *)exe_pending_segments,
				     (uint16_t)((uint16_t)header->segment_count *
						EXE_SEGMENT_ENTRY_SIZE));
		if (result != EXE_EXEC_OK) {
			return result;
		}
	}
	return exe_validate_segments(header, exe_pending_segments);
}


/**
 * Common three-byte JP syscall gate template copied to child 0030h; borrowed
 * immutable linked bytes, not executed by loader.
 */
extern const uint8_t kos_process_page_zero_vector[];
/**
 * Common three-byte view RST28 template copied to child page zero. The view
 * gate owns subsequent mapping/activation behavior.
 */
extern const uint8_t kos_view_vector[];
/** Link-resolved common NMI forwarding cell copied to child 0066h. */
extern const uint8_t kos_process_nmi_vector[];
/**
 * Three-byte JP kos_call_entry template copied to child 0020h, the RST 20h
 * channel-call vector (kernel/process/launch.asm).
 */
extern const uint8_t kos_process_rst20_vector[];
/** The child's RST 20h vector address. */
#define KOS_CALL_VECTOR 0x0020u

/**
 * Reserve slot, optional inherited CWD with the two standard channels, and
 * seven primary pages, then construct zone plan, page zero (the RST 20h,
 * RST 28h, RST 30h and NMI vectors) and the startup block (tail and the
 * standard channel handles). zones must point to four
 * readable bytes; NULL is not accepted. Tail window/length is prevalidated by
 * caller. Copy zones to stack before crossing to another prepared view, which can displace
 * loader metadata. Return pid or negative error; allocation refusals release
 * the slot/resources. Preserving copy windows restore their predecessor after each transfer.
 * Page copies cannot report failure after allocation.
 *
 * Implementation walkthrough:
 * 1. Reserve slot before inherited CWD and capture borrowed origin. A refusal leaves no pages held.
 * 2. Invalidate cached image before allocating seven pages and publishing child
 * identity.
 * 3. Copy four required zone bytes to stack before the manager view displaces the header
 * storage.
 * 4. Initialize page zero/vectors before copying startup metadata and caller tail.
 */
static int exec_child_pages(uint8_t parent_pid, uint16_t args,
			    uint16_t args_length, uint8_t with_cwd,
			    const uint8_t *zones, const char *origin)
{
	uint8_t head[2];
	uint8_t std[2];
	uint8_t *image;
	uint8_t pid;
	int result;

	/* Phase 1: Reserve slot before optional inherited CWD; refusal leaves no pages
	 * held.
	 */
	result = process_slot_alloc();
	if (result < 0) {
		return result;
	}
	pid = (uint8_t)result;
	/*
	 * The child's CWD slot before any page is taken: a full pool fails
	 * the launch cleanly.  The child inherits the parent's CWD (or `/`
	 * for the kernel launcher).
	 */
	if (with_cwd != 0u) {
		result = vfs_process_start(pid, parent_pid, std, origin);
		if (result != 0) {
			process_slot_release(pid);
			return result;
		}
	}
	/* Phase 2: Invalidate cached image before allocating seven pages and publishing
	 * child identity.
	 */
	image = kos_dat_images[pid];
	/*
	 * The row is about to change: the working page0 may hold its last
	 * process's copy.
	 */
	kos_dat_cache_drop();
	if (kos_pages_alloc(pid, (uint8_t)(KOS_DAT_ENTRIES - 1u), image) !=
	    0) {
		process_slot_release(pid);
		return -KOS_ENOSPC;
	}
	image[KOS_DAT_ENTRIES - 1u] = kos_dat_common_page();
	process_table[pid].page0 = image[0];
	process_table[pid].parent = parent_pid;
	process_table[pid].flags = (parent_pid == PROCESS_KERNEL_PARENT)
		? PROCESS_FLAG_KERNEL_PARENT : 0;
	/*
	 * Every zone page's default backing is the page the child owns at
	 * that entry: no other allocation.  The four zone bytes travel on the common stack because the manager
	 * view displaces the header's VFS backing.
	 */
	/* Phase 3: Copy the zone bytes to stack before the manager view displaces
	 * header storage.
	 */
	{
		uint8_t plan[KOS_ZONES_MAX];

		plan[0] = zones[0];
		plan[1] = zones[1];
		plan[2] = zones[2];
		plan[3] = zones[3];
		kos_zone_plan_set(pid, plan);
	}

	/* Phase 4: Initialize page zero/vectors before copying startup metadata and
	 * caller tail.
	 */
	kos_driver_zero(image, 0u, KOS_PAGE_ZERO_END);
	kos_driver_copy((const uint8_t *)0,
		       (uint16_t)kos_process_page_zero_vector, image, 0x0030u,
		       3u);
	kos_driver_copy((const uint8_t *)0, (uint16_t)kos_view_vector, image,
		       KOS_VIEW_VECTOR, 3u);
	kos_driver_copy((const uint8_t *)0, (uint16_t)kos_process_nmi_vector, image,
		       KOS_NMI_ENTRY, 3u);
	kos_driver_copy((const uint8_t *)0, (uint16_t)kos_process_rst20_vector, image,
		       KOS_CALL_VECTOR, 3u);
	if (with_cwd != 0u) {
		kos_driver_copy((const uint8_t *)0, (uint16_t)std, image,
				KOS_STARTUP_STDOUT, 2u);
	}
	/* The cleared OUT span cannot forward an invitation on another
	 * launch. A kernel launch has no caller map or inherited bytes. */
	if (parent_pid != PROCESS_KERNEL_PARENT) {
		kos_driver_copy(kos_caller_map(), KOS_EXEC_OUT, image,
				KOS_EXEC_IN, KOS_EXEC_BYTES);
	}
	head[0] = KOS_STARTUP_VERSION;
	head[1] = (uint8_t)args_length;
	kos_driver_copy((const uint8_t *)0, (uint16_t)head, image,
		       KOS_STARTUP_BASE, 2u);
	/*
	 * The caller's raw tail, byte-exact, through its current mapping;
	 * the NUL after it is page zero's.
	 */
	if (args_length != 0u) {
		kos_driver_copy(kos_caller_map(), args, image,
			       (uint16_t)(KOS_STARTUP_BASE + 2u), args_length);
	}
	return (int)pid;
}

#if KOS_TARGET_TEST_BUILD
/* TEST-ONLY HOOK: raw-ROM input for the process acceptance image. */
int process_prepare_program(const struct process_program *program,
			    uint8_t parent_pid, uint16_t args,
			    uint16_t args_length, struct process_child *child)
{
	uint8_t rom[KOS_DAT_ENTRIES];
	uint8_t *image;
	uint8_t pid;
	uint8_t i;
	int result;

	if (program == (const struct process_program *)0 ||
	    child == (struct process_child *)0 ||
	    args_length > KOS_STARTUP_TAIL_MAX ||
	    (uint32_t)EXE_LOAD_BASE + program->size + program->bss >
		    (uint32_t)EXE_STACK_TOP - EXE_MIN_STACK_SIZE) {
		return -KOS_EINVAL;
	}
	result = exec_child_pages(parent_pid, args, args_length, 1u,
				 (const uint8_t *)0, 0);
	if (result < 0) {
		return result;
	}
	pid = (uint8_t)result;
	image = kos_dat_images[pid];
	for (i = 0u; i < KOS_DAT_ENTRIES; ++i) {
		rom[i] = (uint8_t)(program->page + i);
	}
	kos_driver_copy(rom, program->offset, image, EXE_LOAD_BASE,
		       program->size);
	kos_driver_zero(image, (uint16_t)(EXE_LOAD_BASE + program->size),
		       program->bss);

	child->pid = pid;
	child->page0 = image[0];
	child->entry = program->entry;
	child->stack_top = EXE_STACK_TOP;
	return 0;
}

#endif /* KOS_TARGET_TEST_BUILD */

/**
 * Stack-owned snapshot of eight system DAT page ids, used to describe loader
 * destination across provider remaps. Logical addr indexes these pages; no
 * packed public ABI or lifetime beyond exec_payload.
 */
struct exec_dat {
	uint8_t page[KOS_DAT_ENTRIES];
};

/**
 * Read length bytes at 32-bit offset of the open file into map/addr; NULL
 * map means the loader's own system memory. Each request names its
 * destination's physical pages, so the provider fills memory that is not
 * mapped. Return EXE_EXEC_OK, a negative provider status, or
 * EXE_EXEC_ERR_READ on a short read. Partial writes remain for the caller's
 * rollback; shared exec_pos permits one load only.
 *
 * Implementation walkthrough:
 * 1. Check the logical bound, then snapshot loader page IDs when needed.
 * 2. Per chunk of at most 4096 bytes: translate to a physical seek only
 *    when the logical offset differs from the position.
 * 3. Name the chunk's two logical pages in a slot image and READ into it;
 *    any failed or short read aborts the load.
 * 4. Advance.
 */
static int exec_payload(const struct vfs_open *src, uint32_t offset,
			const uint8_t *map, uint16_t addr, uint16_t length)
{
	struct exec_dat here;
	struct ipc_slot_image image;
	struct kos_ipc_msg msg;
	int result;

	/* Validate logical coordinates before either destination path. */
	if (offset > exec_limit || length > exec_limit - offset) {
		return EXE_EXEC_ERR_FILESIZE;
	}
	/* Phase 1: the loader's own pages. */
	if (map == (const uint8_t *)0) {
		here = *(volatile const struct exec_dat *)KOS_DAT_SYSTEM;
		map = here.page;
	}
	while (length != 0u) {
		uint16_t chunk = (length > IPC_BUF_MAX) ? (uint16_t)IPC_BUF_MAX : length;
		uint8_t slot = (uint8_t)(addr >> 13);

		/* Phase 2: seek only on a discontinuity. */
		if (offset != exec_pos) {
			result = exec_seek(src, exec_base + offset);
			if (result != 0) {
				return result;
			}
		}
		exec_pos = offset + chunk;
		/* Phase 3: the chunk's pages, then the read. */
		image.addr = addr;
		image.length = chunk;
		image.dir = IPC_DIR_OUT;
		image.page0 = map[slot];
		image.page1 = slot + 1u < KOS_DAT_ENTRIES ? map[slot + 1u] : 0u;
		exec_msg(src, &msg, KFILE_OP_READ);
		msg.buffer = (uint16_t)&image;
		msg.word = IPC_BUF_WORD(IPC_DIR_OUT, chunk);
		result = kos_ipc_call_pages(src->endpoint, &msg);
		if (result < 0) {
			return result;
		}
		if (result != (int)chunk) {
			return EXE_EXEC_ERR_READ;
		}
		/* Phase 4: the next chunk. */
		offset = exec_pos;
		addr = (uint16_t)(addr + chunk);
		length = (uint16_t)(length - chunk);
	}
	return EXE_EXEC_OK;
}

/** Allocate one segment while preserving the caller's prepared FILE context. */
static int exec_segment_alloc(uint8_t pid, const struct exe_segment *segment,
			      uint8_t *pages)
{
	struct kos_xmem_system_request request;

	request.op = KOS_XMEM_MANAGER_SEGMENT_ALLOC;
	request.view = pid;
	request.expected = segment->id;
	request.offset = (uint16_t)((uint16_t)segment->kind << 8) | segment->zone;
	request.size = (uint16_t)(segment->image_size + segment->bss_size);
	request.buffer = pages;
	return kos_xmem_system_invoke(&request);
}

/** Pin the child's filled CODE segment under serialized manager ownership. */
static int exec_segment_view(uint8_t pid, uint8_t id)
{
	struct kos_xmem_system_request request;

	request.op = KOS_XMEM_MANAGER_CODE_VIEW;
	request.view = pid;
	request.expected = id;
	return kos_xmem_system_invoke(&request);
}

/**
 * Load primary payload/BSS, allocate and fill each segment object, then pin
 * CODE views only after all segment bytes are ready. Header/table are
 * validated VFS scratch. Only pid/id and stack page lists cross the native
 * manager view. Return first failure without local rollback; process_prepare
 * owns the object release and process_slot_release for all partial allocations.
 *
 * Implementation walkthrough:
 * 1. Load primary bytes before zeroing exactly its declared BSS.
 * 2. Allocate each segment, transfer payload and zero BSS; outer owner rolls back
 * failures.
 * 3. After segment loading, publish pinned CODE views; no unresolved provider
 * state
 * crosses launch.
 */
static int exec_load_child(const struct vfs_open *src,
			   const struct exe_header *header, uint8_t pid,
			   uint8_t *image)
{
	const struct exe_segment *segment;
	uint8_t i;
	int result;

	/* Phase 1: Load primary bytes before zeroing exactly its declared BSS. */
	result = exec_payload(src, header->primary_payload_offset, image,
			      EXE_LOAD_BASE, header->image_size);
	if (result != EXE_EXEC_OK) {
		return result;
	}
	kos_driver_zero(image, (uint16_t)(EXE_LOAD_BASE + header->image_size),
		       header->bss_size);
	/* Phase 2: Allocate each segment, transfer payload and zero BSS; outer owner
	 * rolls back failures.
	 */
	segment = exe_pending_segments;
	for (i = 0u; i < header->segment_count; ++i, ++segment) {
		uint8_t pages[KOS_DAT_ENTRIES]; /* the gate stack: common */

		if (exec_segment_alloc(pid, segment, pages) != 0) {
			return EXE_EXEC_ERR_NOSPACE;
		}
		result = exec_payload(src, segment->payload_offset, pages, 0u,
				      segment->image_size);
		if (result != EXE_EXEC_OK) {
			return result;
		}
		kos_driver_zero(pages, segment->image_size, segment->bss_size);
	}
	/* Phase 3: After segment loading, publish pinned CODE views; no unresolved
	 * provider state crosses launch.
	 */
	segment = exe_pending_segments;
	for (i = 0u; i < header->segment_count; ++i, ++segment) {
		if (segment->kind == EXE_SEG_KIND_CODE) {
			result = exec_segment_view(pid, segment->id);
			if (result < 0) {
				return result;
			}
		}
	}
	return EXE_EXEC_OK;
}

/**
 * Prepare a SUSPENDED child from a borrowed NUL-terminated canonical VFS
 * path under the caller's PATH claim. Validate local arguments, open one file and inspect its
 * metadata before reserving child resources. parent_pid is a valid process
 * id or PROCESS_KERNEL_PARENT. args_length is 0..KOS_STARTUP_TAIL_MAX; args
 * is ignored at zero, otherwise a caller-prevalidated current-map buffer.
 * Copy the tail verbatim and append NUL in child startup block at 0080h.
 * Loader scratch stays in VFS storage rather than placing buffers larger
 * than 32 bytes on the SYS_EXEC common gate stack; preparation fully returns
 * before launch. Return negative provider/allocation error or granular
 * EXE_EXEC_ERR_*; child is written only on complete success. The opened
 * object is released on every path after the open, and a partial child is
 * rolled back. No RUNNING publication occurs here.
 *
 * Implementation walkthrough:
 * 1. Validate local arguments, then open the file as a kernel-held object.
 * 2. Refuse a non-FILE object and a ROMFS entry that is not an executable.
 * 3. Check the admitted logical extent, header and table before allocating a child.
 * 4. Capture origin and reserve child resources only after metadata succeeds.
 * 5. Load all payloads/views, release the object, then roll back a partial
 *    child on error.
 * 6. Publish the prepared value only after every fallible step.
 */
int process_prepare(const char *path, uint8_t parent_pid, uint16_t args,
		    uint16_t args_length, struct process_child *child,
		    const struct process_extent *extent)
{
	struct vfs_open src;
	struct exe_geometry geo;
	uint8_t pid;
	uint32_t file_size = 0u;
	int result;

	/* Phase 1: arguments, then the kernel-held open. */
	if (path == (const char *)0 || child == (struct process_child *)0 ||
	    args_length > KOS_STARTUP_TAIL_MAX) {
		return -KOS_EINVAL;
	}
	result = vfs_ns_open(path, (uint16_t)KFS_O_READ, &src);
	if (result < 0) {
		return result;
	}
	/* Phase 2: an executable FILE. */
	if (src.type != KOS_TYPE_FILE) {
		return -KOS_EISDIR; /* a device object: nothing was opened */
	}
	if (src.endpoint == IPC_EP_ROMFS && src.kind != ROMFS_FLAG_EXE) {
		vfs_object_release(src.endpoint, src.object);
		return EXE_EXEC_ERR_TYPE;
	}
	/* Phase 3: keep one checked source through metadata, header and table. */
	result = exec_file_size(&src, &file_size);
	exec_base = 0u;
	if (result == 0 && extent != 0) {
		if (extent->base > file_size || extent->length == 0u ||
		    extent->length > file_size - extent->base ||
		    extent->base + extent->length > 0x7FFFFFFFul) {
			result = EXE_EXEC_ERR_FILESIZE;
		} else {
			exec_base = extent->base;
			file_size = extent->length;
		}
	}
	exec_limit = file_size;
	if (result == 0) {
		result = exec_read_header(&src);
	}
	if (result == 0) {
		result = exe_validate_header(&exe_pending_header, file_size,
					     &geo);
	}
	if (result == 0) {
		result = exec_read_segments(&src, &exe_pending_header);
	}
	if (result != 0) {
		vfs_object_release(src.endpoint, src.object);
		return result;
	}
	/* Phase 4: the child's slot, CWD, standard channels and pages. */
	result = exec_child_pages(parent_pid, args, args_length, 1u,
				  exe_pending_header.zones, path);
	if (result < 0) {
		vfs_object_release(src.endpoint, src.object);
		return result;
	}
	pid = (uint8_t)result;
	/* Phase 5: load, release the object, roll back on error. */
	result = exec_load_child(&src, &exe_pending_header, pid,
				 kos_dat_images[pid]);
	vfs_object_release(src.endpoint, src.object);
	if (result != EXE_EXEC_OK) {
		process_slot_release(pid);
		return result;
	}
	/* Phase 6: the prepared child. */
	child->pid = pid;
	child->page0 = kos_dat_images[pid][0];
	child->entry = geo.entry;
	child->stack_top = geo.stack_top;
	return 0;
}
