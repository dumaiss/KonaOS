/* KonaOS Mk2 format-4 validation and process loading.
 *
 * process_prepare binds the executable as a FILE and validates the header
 * and segment table before allocating its slot, CWD and seven primary
 * pages. It installs page-zero vectors and startup data, loads the image
 * and BSS, then segment objects and CODE views. ROMFS payloads copy from
 * ROM pages directly; other FILE reads use page-list descriptors bounded
 * by KOS_IPC_DESC_MAX, seeking only between nonconsecutive reads.
 * Failures release views, objects and pages and unbind the source before
 * returning. The child becomes RUNNING only through the common launch gate.
 * Loader metadata stays in its cold set; cross-set inputs use stack copies. */

#include "kernel/syscall/rt.h"
#include "process.h"
#include "kos/errno.h"
#include "kos/syscall.h"
#include "kos/object.h"
#include "kos/protocol.h"
#include "romfs.h"
#include "kernel/ipc/ipc.h"
#include "kernel/syscall/diag.h"
#include "kernel/syscall/xmem.h"
#include "kernel.h"
#include "kernel/vfs/vfs.h"
#include "kernel/memory/mk2/pages.h"
#include "kernel/memory/mk2/view.h"
#define EXEC_BOARD EXE_BOARD_MK2
/* A descriptor-less FILE call (metadata, seek); reads go through
 * exec_payload. */
#define exec_ns_call(file, frame, length, dir) \
	((void)(dir), vfs_ns_file_call((file)->number, (file)->object, \
				       (frame), (const uint8_t *)0, 0u, \
				       (length)))

/* The header of the container being loaded.  It lives in the loader's
 * own data, not on the caller's stack: process_prepare() runs on the gate
 * stack under SYS_EXEC and declares no automatic object larger than 32
 * bytes, and the header must stay visible for the whole load.
 * Single-tasking: exactly one load is in progress at a time. */
static struct exe_header exe_pending_header;

/* The segment table of the container being loaded, beside the header
 * (the loader's own data, for the same reasons). */
static struct exe_segment exe_pending_segments[EXE_MAX_SEGMENTS];

#if defined(__SDCC)
_Static_assert(sizeof(exe_pending_segments) <= 256u,
	       "the segment table must stay small enough for loader data");
#endif

/* --- format validation ------------------------------------------------ */

/* The logical pages 1..6 the header's zones cover, one bit per page
 * (bit n = page n), or bit 0 set when the bytes are not a valid zone set:
 * a nonzero byte is a DATA or CODE zone of 1..6 pages inside pages 1..6,
 * and no two zones share a page.  Page 0 is never a zone, so bit 0 is
 * free to report the error. */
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

/* 1 when the file extent at `*at` of `size` bytes shares a byte with
 * one of the container's own: the header, the primary payload, the
 * segment table and the payloads of the first `rows` rows (an extent is
 * not compared with itself; every end is inside the file already). */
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
			other_size = EXE_MK2_HEADER_SIZE;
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

/* The one up-front feasibility check of a format-4 header: every count,
 * size and file extent, in 32 bits, before anything is allocated or
 * written; the rows follow in exe_validate_segments(). */
int exe_validate_header(const struct exe_header *header, uint32_t file_size,
			struct exe_geometry *out)
{
	uint32_t end;
	uint16_t stack_base;
	uint16_t room;
	uint8_t pages;
	uint8_t page;

	if (header == (const struct exe_header *)0) {
		return EXE_EXEC_ERR_ARG;
	}
	if (header->magic[0] != EXE_MAGIC_0 ||
	    header->magic[1] != EXE_MAGIC_1 ||
	    header->magic[2] != EXE_MAGIC_2 ||
	    header->magic[3] != EXE_MAGIC_3) {
		return EXE_EXEC_ERR_MAGIC;
	}
	if (header->format_version != EXE_MK2_FORMAT_VERSION) {
		return EXE_EXEC_ERR_FORMAT;
	}
	if (header->abi_version != EXE_MK2_ABI_VERSION) {
		return EXE_EXEC_ERR_ABI;
	}
	if (header->flags != EXE_FLAG_NONE) {
		return EXE_EXEC_ERR_FLAGS;
	}
	if (header->board != EXEC_BOARD) {
		return EXE_EXEC_ERR_BOARD;
	}
	if (header->header_size != EXE_MK2_HEADER_SIZE ||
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
	/* The table, then the primary payload, inside the file (no 32-bit
	 * wrap); the payload off the header, the table off both. */
	end = header->segment_table_offset +
	      (uint16_t)((uint16_t)header->segment_count *
			 EXE_SEGMENT_ENTRY_SIZE);
	if (end < header->segment_table_offset || end > file_size) {
		return EXE_EXEC_ERR_SEG_TABLE;
	}
	end = header->primary_payload_offset + header->image_size;
	if (end < header->primary_payload_offset || end > file_size ||
	    header->primary_payload_offset < EXE_MK2_HEADER_SIZE) {
		return EXE_EXEC_ERR_FILESIZE;
	}
	if (exe_clash(header, &header->segment_table_offset,
		      (uint16_t)((uint16_t)header->segment_count *
				 EXE_SEGMENT_ENTRY_SIZE), 0u) != 0u) {
		return EXE_EXEC_ERR_SEG_TABLE;
	}
	/* The stack [stack_top - stack_size, stack_top) below common and
	 * above 0100h, the image and its BSS below it. */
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
	/* Well-formed, disjoint zones holding no stack byte; the entry is
	 * permanent code, on no zone page. */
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

int exe_validate_segments(const struct exe_header *header,
			  const struct exe_segment *rows)
{
	const struct exe_segment *row = rows;
	uint32_t end;
	uint16_t size;
	uint8_t total = 0u;
	uint8_t byte;
	uint8_t i;

	for (i = 0u; i < header->segment_count; ++i, ++row) {
		if (row->id != (uint8_t)(i + 1u)) {
			return EXE_EXEC_ERR_SEGMENT;
		}
		if (row->kind != EXE_SEG_KIND_CODE &&
		    row->kind != EXE_SEG_KIND_DATA) {
			return EXE_EXEC_ERR_SEG_KIND;
		}
		/* A nonempty image, image + BSS within EXE_SEG_MAX_BYTES, its
		 * payload inside the file and its own bytes. */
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
		/* An unbound blob is DATA at 0; a bound row lies in a declared
		 * zone of its kind, linked at the zone's base. */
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
		total = (uint8_t)(total + (uint8_t)(size >> 13) +
				  (uint8_t)((size & 0x1FFFu) != 0u));
	}
	return (total == header->total_segment_pages) ? EXE_EXEC_OK
						     : EXE_EXEC_ERR_SEG_SLOTS;
}


/* One descriptor-less FILE call for metadata, seek or sync. Payload
 * reads use exec_payload and page-list descriptors. Returns call status. */
static int exec_file_call(const struct vfs_handle_entry *file, uint8_t op,
			  uint8_t arg0, uint16_t arg1, uint16_t length,
			  uint8_t dir, struct kos_ipc_frame *reply)
{
	struct kos_ipc_frame frame;
	int result;

	frame.op = op;
	frame.flags = 0u;
	frame.desc = KOS_IPC_DESC_NONE;
	frame.arg0 = arg0;
	frame.arg1 = arg1;
	frame.payload[0] = file->object;
	result = exec_ns_call(file, &frame, length, dir);
	if (reply != (struct kos_ipc_frame *)0) {
		*reply = frame;
	}
	return result;
}

/* The file's size, from the FILE metadata operation. */
static int exec_file_size(const struct vfs_handle_entry *file,
			  uint32_t *size)
{
	struct kos_ipc_frame frame;
	int result;

	result = exec_file_call(file, KFILE_OP_META, 0u, 0u, 0u,
				KOS_IPC_DESC_NONE, &frame);
	if (result < 0) {
		return result;
	}
	*size = (uint32_t)frame.payload[4] |
		((uint32_t)frame.payload[5] << 8) |
		((uint32_t)frame.payload[6] << 16) |
		((uint32_t)frame.payload[7] << 24);
	return 0;
}

static int exec_seek(const struct vfs_handle_entry *file, uint32_t offset)
{
	struct kos_ipc_frame frame;
	int result;

	frame.op = KFILE_OP_SEEK;
	frame.flags = 0u;
	frame.desc = KOS_IPC_DESC_NONE;
	frame.arg0 = KFS_SEEK_SET;
	frame.arg1 = 0u;
	frame.payload[0] = file->object;
	frame.payload[1] = (uint8_t)offset;
	frame.payload[2] = (uint8_t)(offset >> 8);
	frame.payload[3] = (uint8_t)(offset >> 16);
	frame.payload[4] = (uint8_t)(offset >> 24);
	result = exec_ns_call(file, &frame, 0u, KOS_IPC_DESC_NONE);
	return result;
}

/* The bound executable's FILE position after the last read: a read that
 * continues there takes no seek.  Unknown until the header is read. */
#define EXEC_POS_UNKNOWN 0xFFFFFFFFul
static uint32_t exec_pos;

static int exec_payload(const struct vfs_handle_entry *file,
			uint32_t offset, const uint8_t *map, uint16_t addr,
			uint16_t length);

/* Read the EXE header into the loader's own storage; a short file is
 * EXE_EXEC_ERR_FILESIZE. */
static int exec_read_header(const struct vfs_handle_entry *file)
{
	int result;

	exec_pos = EXEC_POS_UNKNOWN;
	result = exec_payload(file, 0u, (const uint8_t *)0,
			      (uint16_t)&exe_pending_header,
			      EXE_MK2_HEADER_SIZE);
	return (result == EXE_EXEC_ERR_READ) ? EXE_EXEC_ERR_FILESIZE : result;
}

/* The loader reads forward from a fixed offset and never needs the reply
 * position, so no KFILE_OP_SEEK/CUR/END use exists. */

/* Release the bound executable: the provider's release runs (a driver's
 * CLOSE for `/fs`, the entry itself for ROMFS), then the entry. */
static void exec_close(const struct vfs_handle_entry *file, uint8_t pid)
{
	(void)vfs_ns_unbind(pid, file->number);
}


/* `length` bytes at `offset` into the loader's own `dst`. */
#define exec_stream(file, offset, dst, length) \
	exec_payload((file), (offset), (const uint8_t *)0, (uint16_t)(dst), \
		     (length))

/* Read the segment table into the loader's own storage and validate every
 * row against the header before anything is allocated
 * (exe_validate_segments). */
static int exec_read_segments(const struct vfs_handle_entry *file,
			      const struct exe_header *header)
{
	int result;

	if (header->segment_count != 0u) {
		result = exec_stream(file, header->segment_table_offset,
				     (uint8_t *)exe_pending_segments,
				     (uint16_t)((uint16_t)header->segment_count *
						EXE_SEGMENT_ENTRY_SIZE));
		if (result != EXE_EXEC_OK) {
			return result;
		}
	}
	return exe_validate_segments(header, exe_pending_segments);
}


/* The 0030h vector (kernel/process/launch.asm), the view vector
 * (kernel/memory/mk2/view_ops.asm) and the NMI entry every program page-0
 * image carries (architecture 2.7.3, 2.7.6, 4.12). */
extern const uint8_t kos_process_page_zero_vector[];
extern const uint8_t kos_view_vector[];
static const uint8_t exec_nmi_entry[3] = {
	0xC3u, (uint8_t)KOS_RT_VECTOR, (uint8_t)(KOS_RT_VECTOR >> 8)
};

/* Every allocating step first (slot, the CWD when `with_cwd`, pages), then
 * the child's zone plan (`zones`: the header's four zone bytes, null for a
 * program with none) and its page zero (zeroed, the three entry stubs, the
 * startup block); the callers place the image and its BSS.  Nothing else
 * is cleared (architecture 4.8).  The copies cannot fail once the pages are owned.
 * Returns the pid, or a negative error with nothing held. */
static int exec_child_pages(uint8_t parent_pid, uint16_t args,
			    uint16_t args_length, uint8_t with_cwd,
			    const uint8_t *zones)
{
	uint8_t head[2];
	uint8_t *image;
	uint8_t pid;
	int result;

	result = process_slot_alloc();
	if (result < 0) {
		return result;
	}
	pid = (uint8_t)result;
	/* The child's CWD slot before any page is taken: a full pool fails
	 * the launch cleanly.  The child inherits the parent's CWD (or `/`
	 * for the kernel launcher). */
	if (with_cwd != 0u) {
		result = vfs_process_start(pid, parent_pid);
		if (result != 0) {
			process_slot_release(pid);
			return result;
		}
	}
	image = kos_dat_images[pid];
	/* The row is about to change: the working bank may hold its last
	 * process's copy. */
	kos_dat_cache_drop();
	if (kos_pages_alloc(pid, (uint8_t)(KOS_DAT_ENTRIES - 1u), image) !=
	    0) {
		process_slot_release(pid);
		return -KOS_ENOSPC;
	}
	image[KOS_DAT_ENTRIES - 1u] = kos_dat_common_page();
	process_table[pid].bank = image[0];
	process_table[pid].parent = parent_pid;
	process_table[pid].flags = (parent_pid == PROCESS_KERNEL_PARENT)
		? PROCESS_FLAG_KERNEL_PARENT : 0;
	/* Every zone page's default backing is the page the child owns at
	 * that entry: no other allocation.  The plan crosses to cold set 1
	 * as a copy on the stack: `zones` is the header in this set's
	 * window, which the crossing evicts. */
	{
		uint8_t plan[KOS_ZONES_MAX];

		plan[0] = zones[0];
		plan[1] = zones[1];
		plan[2] = zones[2];
		plan[3] = zones[3];
		kos_zone_plan_set(pid, plan);
	}

	kos_pages_zero(image, 0u, KOS_PAGE_ZERO_END);
	kos_pages_copy((const uint8_t *)0,
		       (uint16_t)kos_process_page_zero_vector, image, 0x0030u,
		       3u);
	kos_pages_copy((const uint8_t *)0, (uint16_t)kos_view_vector, image,
		       KOS_VIEW_VECTOR, 3u);
	kos_pages_copy((const uint8_t *)0, (uint16_t)exec_nmi_entry, image,
		       KOS_NMI_ENTRY, 3u);
	head[0] = KOS_STARTUP_VERSION;
	head[1] = (uint8_t)args_length;
	kos_pages_copy((const uint8_t *)0, (uint16_t)head, image,
		       KOS_STARTUP_BASE, 2u);
	/* The caller's raw tail, byte-exact, through its current mapping;
	 * the NUL after it is page zero's. */
	if (args_length != 0u) {
		kos_pages_copy(kos_caller_map(), args, image,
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
				 (const uint8_t *)0);
	if (result < 0) {
		return result;
	}
	pid = (uint8_t)result;
	image = kos_dat_images[pid];
	for (i = 0u; i < KOS_DAT_ENTRIES; ++i) {
		rom[i] = (uint8_t)(program->page + i);
	}
	kos_pages_copy(rom, program->offset, image, EXE_LOAD_BASE,
		       program->size);
	kos_pages_zero(image, (uint16_t)(EXE_LOAD_BASE + program->size),
		       program->bss);

	child->pid = pid;
	child->bank = image[0];
	child->entry = program->entry;
	child->stack_top = EXE_STACK_TOP;
	return 0;
}

#endif /* KOS_TARGET_TEST_BUILD */

/* The loader's own mapping, by page: a driver's call remaps the cold
 * set, so a read into the loader's data names its pages. */
struct exec_dat {
	uint8_t page[KOS_DAT_ENTRIES];
};

/* `length` payload bytes at file offset `offset` to `addr` through the page
 * list `map` (the child's image, a segment's pages; null: `addr` is the
 * loader's own memory): a `/system` EXE straight from the store's ROM
 * pages, any other FILE straight from its provider, KOS_IPC_DESC_MAX bytes
 * a FILE read into the pages with no staging copy, and a seek only where
 * a read does not continue the last.  Returns a native provider error
 * (negative) or a EXE_EXEC_ERR_* code. */
static int exec_payload(const struct vfs_handle_entry *file,
			uint32_t offset, const uint8_t *map, uint16_t addr,
			uint16_t length)
{
	struct kos_ipc_frame frame;
	struct exec_dat here;
	int result;

	if (file->endpoint == VFS_NS_FILE_ENDPOINT) {
		if (romfs_read_pages(&file->u.ns.romfs, offset, map, addr,
				     length) != (int)length) {
			return EXE_EXEC_ERR_READ;
		}
		return EXE_EXEC_OK;
	}
	if (map == (const uint8_t *)0) {
		here = *(volatile const struct exec_dat *)KOS_DAT_SYSTEM;
		map = here.page;
	}
	while (length != 0u) {
		uint16_t chunk = (length > KOS_IPC_DESC_MAX)
			? (uint16_t)KOS_IPC_DESC_MAX : length;

		if (offset != exec_pos) {
			result = exec_seek(file, offset);
			if (result != 0) {
				return result;
			}
		}
		/* A failed read ends the load; the next one seeks. */
		exec_pos = offset + chunk;
		frame.op = KFILE_OP_READ;
		frame.flags = 0u;
		frame.desc = KOS_IPC_DESC_NONE;
		frame.arg0 = 0u;
		frame.arg1 = chunk;
		frame.payload[0] = file->object;
		result = vfs_ns_file_call(file->number, file->object, &frame,
					  map, addr, chunk);
		if (result < 0) {
			return result;
		}
		if (result != (int)chunk) {
			return EXE_EXEC_ERR_READ;
		}
		offset = exec_pos;
		addr = (uint16_t)(addr + chunk);
		length = (uint16_t)(length - chunk);
	}
	return EXE_EXEC_OK;
}

/* The primary image and its BSS, then each segment: its object's pages
 * (kos_xmem_segment_alloc, in table order), its payload from offset 0 of
 * the object and its zeroed BSS; a bound segment's offset 0 is its zone's
 * base.  Then the one view of each CODE segment (kos_xmem_code_view): the
 * object, the zone and the pages it shows are the segment's, so nothing
 * crosses to the other cold set but the pid and the id.  A failure
 * leaves what was placed for the rollback. */
static int exec_load_child(const struct vfs_handle_entry *file,
			   const struct exe_header *header, uint8_t pid,
			   uint8_t *image)
{
	const struct exe_segment *segment;
	uint8_t i;
	int result;

	result = exec_payload(file, header->primary_payload_offset, image,
			      EXE_LOAD_BASE, header->image_size);
	if (result != EXE_EXEC_OK) {
		return result;
	}
	kos_pages_zero(image, (uint16_t)(EXE_LOAD_BASE + header->image_size),
		       header->bss_size);
	segment = exe_pending_segments;
	for (i = 0u; i < header->segment_count; ++i, ++segment) {
		uint8_t pages[KOS_DAT_ENTRIES]; /* the gate stack: common */

		if (kos_xmem_segment_alloc(pid, segment->id, segment->kind,
					   segment->zone,
					   (uint16_t)(segment->image_size +
						      segment->bss_size),
					   pages) != 0) {
			return EXE_EXEC_ERR_NOSPACE;
		}
		result = exec_payload(file, segment->payload_offset, pages, 0u,
				      segment->image_size);
		if (result != EXE_EXEC_OK) {
			return result;
		}
		kos_pages_zero(pages, segment->image_size, segment->bss_size);
	}
	segment = exe_pending_segments;
	for (i = 0u; i < header->segment_count; ++i, ++segment) {
		if (segment->kind == EXE_SEG_KIND_CODE) {
			result = kos_xmem_code_view(pid, segment->id);
			if (result < 0) {
				return result;
			}
		}
	}
	return EXE_EXEC_OK;
}

/* The EXE container loader on pages:
 * the path binds as a FILE (a `/system` one must be an EXE entry), the
 * format-4 header and the segment table are read and validated before
 * anything is allocated, then the slot, the CWD and the pages, page zero
 * and the startup block, the image and its BSS, the segments and the CODE
 * segments' views; the source is unbound before the child is entered.
 * Every failure after the slot rolls back through process_slot_release(),
 * which releases the views, then the segments' objects and the pages. */
int process_prepare(const char *path, uint8_t parent_pid, uint16_t args,
		    uint16_t args_length, struct process_child *child)
{
	struct vfs_handle_entry *file;
	struct exe_geometry geo;
	uint8_t type = 0u;
	uint8_t pid;
	uint32_t file_size = 0u;
	int result;

	if (path == (const char *)0 || child == (struct process_child *)0 ||
	    args_length > KOS_STARTUP_TAIL_MAX) {
		return -KOS_EINVAL;
	}
	vfs_ws_enter(VFS_WS_VIEW_PATH);
	result = vfs_ns_bind(vfs_owner_current(), path,
			     (uint16_t)KFS_O_READ, &type);
	vfs_ws_leave(VFS_WS_VIEW_PATH);
	if (result < 0) {
		return result;
	}
	if (type != KOS_TYPE_FILE) {
		(void)vfs_ns_unbind(vfs_owner_current(), (uint8_t)result);
		return -KOS_EISDIR;
	}
	file = vfs_handle_find(vfs_owner_current(), (uint8_t)result);
	if (file == (struct vfs_handle_entry *)0) {
		return -KOS_EINVAL;
	}
	if (file->endpoint == VFS_NS_FILE_ENDPOINT &&
	    file->u.ns.romfs.flags != ROMFS_FLAG_EXE) {
		exec_close(file, vfs_owner_current());
		return EXE_EXEC_ERR_TYPE;
	}
	result = exec_file_size(file, &file_size);
	if (result == 0) {
		result = exec_read_header(file);
	}
	if (result == 0) {
		result = exe_validate_header(&exe_pending_header, file_size,
					     &geo);
	}
	if (result == 0) {
		result = exec_read_segments(file, &exe_pending_header);
	}
	if (result != 0) {
		exec_close(file, vfs_owner_current());
		return result;
	}
	result = exec_child_pages(parent_pid, args, args_length, 1u,
				  exe_pending_header.zones);
	if (result < 0) {
		exec_close(file, vfs_owner_current());
		return result;
	}
	pid = (uint8_t)result;
	result = exec_load_child(file, &exe_pending_header, pid,
				 kos_dat_images[pid]);
	exec_close(file, vfs_owner_current());
	if (result != EXE_EXEC_OK) {
		process_slot_release(pid);
		return result;
	}

	child->pid = pid;
	child->bank = kos_dat_images[pid][0];
	child->entry = geo.entry;
	child->stack_top = geo.stack_top;
	return 0;
}
