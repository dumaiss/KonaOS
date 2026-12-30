/*
 * START validates a FILE and reserves the complete child. A private loop in
 * its primary page zero then invokes one bounded step per ordinary RST 30h.
 * The serialized VFS scratch is borrowed only during admission. Each child
 * owns its FILE, cursor and map rows independently until entry or retirement.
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
 * Serialized loader VFS header scratch, stable through admission.
 * Never pass its pointer to a callee that evicts the active VFS view; copy cross-
 * set inputs to stack first.
 */
static struct exe_header exe_pending_header;

/**
 * Serialized loader VFS segment rows, bounded by EXE_MAX_SEGMENTS and
 * retained through admission. exe_clash consults this exact storage;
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
 * Validate format-4/ABI-5 metadata before any child allocation. Return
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
	if (header->flags & (uint8_t)~EXE_FLAG_TEXT) {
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

/* Only admission uses these scratch coordinates. No subsequent request
 * depends on them after transfer to the process record. */
static uint32_t exec_pos, exec_base;

/**
 * Issue a single exact physical read. The admitted range is at most 512
 * bytes and so it spans at most two destinations. Copy page identities
 * before any provider mapping. No position credit for EOF or a short read.
 */
static int exec_read(const struct vfs_open *src, const uint8_t *map,
		     uint16_t addr, uint16_t length)
{
	struct ipc_slot_image image;
	struct kos_ipc_msg msg;
	uint8_t slot = (uint8_t)(addr >> 13);
	int result;

	image.addr = addr;
	image.length = length;
	image.dir = IPC_DIR_OUT;
	image.page0 = map[slot];
	image.page1 = slot < 7u ? map[slot+1u] : 0u;
	exec_msg(src, &msg, KFILE_OP_READ);
	msg.buffer = (uint16_t)&image;
	msg.word = IPC_BUF_WORD(IPC_DIR_OUT, length);
	result = kos_ipc_call_pages(src->endpoint, &msg);
	if (result < 0) return result;
	return result == (int)length ? 0 : EXE_EXEC_ERR_READ;
}

/** Read the header or checked table into the currently installed VFS view.
 * Callers check minimum header length and the entire segment table extent. */
static int exec_stream(const struct vfs_open *src, uint32_t offset,
		       uint8_t *dst, uint16_t length)
{
	int result;
	if (offset != exec_pos) {
		result = exec_seek(src, exec_base + offset);
		if (result) return result;
	}
	result = exec_read(src, (const uint8_t *)KOS_DAT_SYSTEM, (uint16_t)dst, length);
	if (!result) exec_pos = offset + length;
	return result;
}

/** The first seek admits the logical base. Short headers are size errors. */
static int exec_read_header(const struct vfs_open *src)
{
	int result;
	exec_pos = 0xFFFFFFFFul;
	result = exec_stream(src, 0, (uint8_t *)&exe_pending_header, EXE_HEADER_SIZE);
	return result == EXE_EXEC_ERR_READ ? EXE_EXEC_ERR_FILESIZE : result;
}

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
/** Child 0038h. Erased flash, and so a closed zone, reads FFh, which is
 * RST 38h: a program that runs there ends here. An argument block outside
 * 0100h-1FFFh makes EXIT end it with status KOS_EFAULT. Its stack may be the
 * cause, so take the top of its own page zero. */
static const uint8_t process_trap[] = {
	0x31, 0x00, 0x20,	/* ld sp,#0x2000 */
	0xAF,			/* xor a: EXIT */
	0x67, 0x6F,		/* ld h,a; ld l,a */
	0xF7,			/* rst 30h */
};
#define KOS_TRAP_VECTOR 0x0038u

/* Serialized loader scratch survives copy-window displacement. */
uint8_t exec_image[KOS_DAT_ENTRIES];

/**
 * Reserve slot, optional inherited CWD with the two standard channels, and
 * the primary pages outside zones, then construct zone plan, page zero (the RST 20h,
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
 * 2. Invalidate cached image before allocating primary pages and publishing child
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
	 * Initialize the slot's namespace before taking pages. Origin admission
	 * can fail. A new child inherits the parent's CWD (root at boot).
	 */
	if (with_cwd != 0u) {
		result = vfs_process_start(pid, parent_pid, std, origin);
		if (result != 0) {
			process_slot_release(pid);
			return result;
		}
	}
	/* Phase 2: Invalidate cached image before allocating primary pages and publishing
	 * child identity.
	 */
	image = exec_image;
	/*
	 * The row is about to change: the working page0 may hold its last
	 * process's copy.
	 */
	kos_dat_cache_drop();
	/* A page under a zone holds nothing: its entry names a ROM page, and
	 * only the others take SRAM. The validated plan never covers page 0. */
	{
		uint8_t zoned = exe_zone_pages(zones);
		uint8_t n;
		for (n = 0; n < KOS_DAT_ENTRIES - 1u; ++n, zoned >>= 1) {
			image[n] = KOS_DAT_ABSENT;
			if (!(zoned & 1u) && kos_pages_alloc(pid, 1u, &image[n])) {
				process_slot_release(pid);
				return -KOS_ENOSPC;
			}
		}
		image[KOS_DAT_ENTRIES - 1u] = kos_dat_common_page();
		for (n = 0; n < KOS_DAT_ENTRIES; ++n) PROCESS(pid).home[n] = image[n];
	}
	PROCESS(pid).parent = parent_pid;
	PROCESS(pid).flags = (parent_pid == PROCESS_KERNEL_PARENT)
		? PROCESS_FLAG_KERNEL_PARENT : 0;
	/*
	 * The four zone bytes travel on the common stack because the manager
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
	kos_driver_copy((const uint8_t *)0, (uint16_t)process_trap, image,
		       KOS_TRAP_VECTOR, sizeof process_trap);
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
	static const uint8_t no_zones[KOS_ZONES_MAX] = {0};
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
	result = exec_child_pages(parent_pid, args, args_length, 1u, no_zones, 0);
	if (result < 0) {
		return result;
	}
	pid = (uint8_t)result;
	image = exec_image;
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
	PROCESS(pid).load_stack = EXE_STACK_TOP; /* as the real loader does */
	return 0;
}

#endif /* KOS_TARGET_TEST_BUILD */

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

/* The bootstrap is LD A,selector / RST 30h / JR back. Its stack
 * consumes only the last 48 bytes of the temporary prefix. */
static const uint8_t load_loop[] = { 0x3E, PROCESS_LOAD_STEP, 0xF7, 0x18, 0xFB };
#define PREFIX (PROCESS_LOAD_TOP - EXE_LOAD_BASE)
_Static_assert(EXE_LOAD_BASE + sizeof(exe_pending_segments) == PROCESS_LOAD_MAPS &&
	PROCESS_LOAD_MAPS + EXE_MAX_SEGMENTS * KOS_DAT_ENTRIES == PROCESS_LOAD_LOOP &&
	PROCESS_LOAD_LOOP + sizeof(load_loop) <= PROCESS_LOAD_TOP - 48u,
	"child load prefix layout");

/**
 * Reserve segment pages and closed CODE descriptors before publication.
 * The manager displaces VFS, so each request and returned list live on
 * the common stack. Copy only the validated rows and zero-padded maps.
 * A refusal leaves every reservation with the prepared child for teardown.
 */
static int exec_reserve(uint8_t pid)
{
	uint8_t i;
	uint8_t count = exe_pending_header.segment_count;
	kos_driver_copy(0, (uint16_t)exe_pending_segments, exec_image,
			EXE_LOAD_BASE, (uint16_t)count * EXE_SEGMENT_ENTRY_SIZE);
	for (i = 0; i < count; ++i) {
		uint8_t pages[8] = { 0 };
		int result = exec_segment_alloc(pid, &exe_pending_segments[i], pages);
		if (result) return result;
		kos_driver_copy(0, (uint16_t)pages, exec_image,
				PROCESS_LOAD_MAPS + (uint16_t)i * 8u, 8);
	}
	kos_driver_copy(0, (uint16_t)load_loop, exec_image,
			PROCESS_LOAD_LOOP, sizeof(load_loop));
	return 0;
}

void process_load_close(uint8_t pid)
{
	struct process *p = &PROCESS(pid);
	if (p->load_owned) {
		p->load_owned = 0;
		vfs_object_release(p->load_endpoint, p->load_object);
	}
}

/** Finalize only rows already owned by this loading process. */
static int exec_commit(uint8_t pid)
{
	struct kos_xmem_system_request request;
	request.op = KOS_XMEM_MANAGER_CODE_COMMIT;
	request.view = pid;
	return kos_xmem_system_invoke(&request);
}

/**
 * Implementation walkthrough:
 * 1. Select primary, segment or terminal prefix. The gate lends page zero,
 *    so all row fields are accessible directly until a mapping is borrowed.
 *    Snapshot the active page list and source outside DATA5/6.
 * 2. Advance across finished extents, clearing only declared BSS. Do not
 *    seek on an exact continuation. A discontinuity consumes its own step.
 * 3. Stage every final operand before overwriting the loop and its stack.
 *    From this point both success and failure abandon the gate return.
 */
int process_load_step(void)
{
	uint8_t pid = process_running_pid;
	struct process *p = &PROCESS(pid);
	struct vfs_open src;
	uint8_t *map;
	uint16_t cursor, image, end, addr, n;
	uint32_t offset;
	int result;

	/* Phase 1. Primary and segment ranges are relative to their own bases. */
	src.endpoint = p->load_endpoint;
	src.object = p->load_object;
	for (;;) {
		map = process_home;
		offset = p->load_offset;
		if (p->load_index > p->load_count) {
			n = p->load_image < PREFIX ? p->load_image : PREFIX;
			addr = EXE_LOAD_BASE;
			break;
		}
		cursor = p->load_cursor;
		if (p->load_index == 0) {
			image = p->load_image;
			end = image + p->load_bss;
			addr = EXE_LOAD_BASE + cursor;
		} else {
			uint8_t i = p->load_index - 1u;
			/* Every row starts in page 01h. Keep the high byte
			 * independent of SDCC's array index register allocation. */
			const struct exe_segment *row = (const struct exe_segment *)
				(EXE_LOAD_BASE | (uint8_t)(i << 4));
			image = row->image_size;
			end = image + row->bss_size;
			offset = row->payload_offset;
			map = (uint8_t *)(PROCESS_LOAD_MAPS + (uint16_t)i * 8u);
			addr = cursor;
		}
		/* Phase 2. A short primary may end entirely inside the prefix.
		 * Image and BSS bytes under a zone have no page: pass over them. */
		if (cursor < end && map[addr >> 13] < KOS_DAT_SRAM_FIRST) {
			p->load_cursor = cursor + (0x2000u - (addr & 0x1FFFu));
			continue;
		}
		if (cursor < image) {
			offset += cursor;
			n = image - cursor;
			if (n > 512u) n = 512u;
			break;
		}
		if (cursor < end) {
			/* Stop at a page end: the next page may be absent. Image
			 * reads are aligned and never cross one. */
			n = 0x2000u - (addr & 0x1FFFu);
			if (n > 2048u) n = 2048u;
			if (n > end - cursor) n = end - cursor;
			kos_driver_zero(map, addr, n);
			p->load_cursor = cursor + n;
			return 0;
		}
		++p->load_index;
		p->load_cursor = 0;
	}
	if (offset > p->load_limit || n > p->load_limit - offset)
		return EXE_EXEC_ERR_READ;
	if (offset != p->load_pos) {
		result = exec_seek(&src, p->load_base + offset);
		if (!result) p->load_pos = offset;
		return result;
	}
	/* Phase 3. The saved PC and temporary stack are now disposable. */
	if (p->load_index > p->load_count) {
		kos_driver_zero(process_home, EXE_LOAD_BASE, PREFIX);
		result = exec_read(&src, process_home, EXE_LOAD_BASE, n);
		if (result) return result;
		process_load_close(pid);
		if (p->load_count && exec_commit(pid)) return EXE_EXEC_ERR_READ;
		return 1;
	}
	result = exec_read(&src, map, addr, n);
	if (!result) {
		p->load_pos = offset + n;
		p->load_cursor += n;
	}
	return result;
}

/**
 * Prepare a detached child from a borrowed NUL-terminated canonical VFS
 * path under the caller's PATH claim. Validate local arguments, open one file and inspect its
 * metadata before reserving child resources. parent_pid is a valid process
 * id or PROCESS_KERNEL_PARENT. args_length is 0..KOS_STARTUP_TAIL_MAX; args
 * is ignored at zero, otherwise a caller-prevalidated current-map buffer.
 * Copy the tail verbatim and append NUL in child startup block at 0080h.
 * Loader scratch stays in VFS storage rather than placing buffers larger
 * than 32 bytes on the START common gate stack; preparation fully returns
 * before launch. Return negative provider/allocation error or granular
 * EXE_EXEC_ERR_*; child is written only on complete success. The opened
 * FILE transfers to the prepared child on success. A partial child is
 * rolled back. No RUNNING publication occurs here.
 *
 * Implementation walkthrough:
 * 1. Validate local arguments, then open the file as a kernel-held object.
 * 2. Refuse a non-FILE object and a ROMFS entry that is not an executable.
 * 3. Check the admitted logical extent, header and table before allocating a child.
 * 4. Capture origin and reserve child resources only after metadata succeeds.
 * 5. Transfer FILE ownership and reserve the remaining pages and views.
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
	if (result == 0) {
		result = file_size < EXE_HEADER_SIZE ? EXE_EXEC_ERR_FILESIZE : exec_read_header(&src);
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
	/* Phase 5. The slot starts clear. Ownership is exclusive even on rollback. */
	{
		struct process *p = &PROCESS(pid);
		p->load_endpoint = src.endpoint;
		p->load_object = src.object;
		p->load_owned = 1;
		p->load_base = exec_base;
		p->load_limit = file_size;
		p->load_pos = exec_pos;
		p->load_offset = exe_pending_header.primary_payload_offset;
		p->load_image = exe_pending_header.image_size;
		p->load_bss = exe_pending_header.bss_size;
		p->load_entry = geo.entry;
		p->load_stack = geo.stack_top;
		p->load_count = exe_pending_header.segment_count;
		p->load_cursor = PREFIX;
	}
	result = exec_reserve(pid);
	if (result) {
		process_slot_release(pid);
		return result;
	}
	/* Phase 6. First dispatch enters the loop with its own temporary stack. */
	child->pid = pid;
	child->page0 = exec_image[0];
	child->entry = PROCESS_LOAD_LOOP;
	child->stack_top = PROCESS_LOAD_TOP;
	return 0;
}
