/* KonaOS EXE v2 native executable container.
 *
 * EXE v2 is the only executable container (architecture 6.7): a primary
 * image loaded at logical 0100h plus zero or more auxiliary segments.
 * It is packed by tools/exepack.py and loaded from the namespace by
 * kernel/process/exec.c; see docs/exe-format.md.
 *
 * Packed little-endian 36-byte header, then the primary payload, the
 * segment table and the segment payloads:
 *
 *   00 magic[4]                "KEX2"
 *   04 format_version          3
 *   05 abi_version             1
 *   06 flags                   0
 *   07 board                   EXE_BOARD_* (the CPU board it runs on)
 *   08 header_size             36
 *   0A segment_count           rows in the segment table (0..8)
 *   0B total_segment_slots     whole 8-KiB slots all segments need
 *   0C primary_image_size      bytes copied to 0100h
 *   0E primary_bss_size        bytes zeroed after the primary image
 *   10 entry_offset            entry = 0100h + entry_offset
 *   12 stack_size              reserved stack [E000h-stack_size, E000h)
 *   14 segment_table_offset    u32 file offset of the segment table
 *   18 primary_payload_offset  u32 file offset of the primary payload
 *   1C file_size               u32 total container size
 *   20 zones[4]                one byte per data zone id 1..4 (0: none)
 *
 * Segment table row (16 bytes):
 *
 *   00 id             1..segment_count, ascending
 *   01 kind           EXE_SEG_KIND_*
 *   02 image_size     bytes copied into the segment's memory
 *   04 bss_size       bytes zeroed after the segment image
 *   06 flags          EXE_SEG_FLAG_*
 *   08 payload_offset u32 file offset of the segment payload
 *   0C reserved1      0
 *
 * The layout above is the Zephyr-80 (Mk1) board's: format 3, ABI 1.  The
 * Zephyr-80 Mk2 board's container (KOS_BOARD_MK2) is format 4, ABI 2: the
 * same first 36 bytes except that 0B is total_segment_pages, then
 *
 *   24 stack_top              exclusive top of [stack_top-stack_size,
 *                             stack_top), at most E000h
 *   26 reserved               0
 *
 * for a 40-byte header, and a segment row of
 *
 *   00 id             1..segment_count, ascending
 *   01 kind           EXE_SEG_KIND_CODE or EXE_SEG_KIND_DATA
 *   02 image_size     bytes copied into the segment's object
 *   04 bss_size       bytes zeroed after the segment image
 *   06 zone           CODE: a declared CODE zone; DATA: 0 (an unbound
 *                     blob) or a declared DATA zone
 *   07 flags          0
 *   08 payload_offset u32 file offset of the segment payload
 *   0C link_base      a bound segment's zone base; a blob's 0
 *   0E reserved       0
 *
 * Every file offset and the total size are 32-bit, so a container may
 * exceed 64 KiB.  The loader's up-front feasibility check reads the whole
 * header (image/BSS/stack geometry, segment_count, total_segment_slots,
 * table and payload placement) before it allocates or writes anything;
 * the host packer proves the same boundaries so a bad link cannot reach
 * the store.
 *
 * The header and row structs may be overlaid on container bytes; SDCC
 * z80 does not insert padding and the compile-time assertions pin every
 * field offset.  The result codes below are produced by this reader and
 * mirrored by tools/exepack.py (the host parity test cross-checks them).
 */

#ifndef KONAOS_EXE_H
#define KONAOS_EXE_H

#include "kos/types.h"
#include "kos/errno.h"

/* --- format constants ------------------------------------------------- */

#define EXE_MAGIC_0 'K' /* 0x4B */
#define EXE_MAGIC_1 'E' /* 0x45 */
#define EXE_MAGIC_2 'X' /* 0x58 */
#define EXE_MAGIC_3 '2' /* 0x32 */

#define EXE_FORMAT_VERSION 3u
#define EXE_ABI_VERSION    1u
#define EXE_FLAG_NONE      0u

/* The CPU board a program is built for (header offset 07): its SDK's
 * mapping members open the far window the way that board does, so a
 * loader refuses a program built for another board (EXE_EXEC_ERR_BOARD,
 * which SYS_EXEC reports as KOS_EBOARD).  Any other value is refused by
 * the packer and every loader. */
#define EXE_BOARD_MK1 0u /* Zephyr-80: the banking latch        */
#define EXE_BOARD_MK2 1u /* Zephyr-80 Mk2: the LS612 DAT mapper */

#define EXE_HEADER_SIZE        36u
#define EXE_SEGMENT_ENTRY_SIZE 16u

/* The Zephyr-80 Mk2 container (KOS_BOARD_MK2): a loader of either board
 * refuses the other board's format version (EXE_EXEC_ERR_FORMAT). */
#define EXE_MK2_FORMAT_VERSION 4u
#define EXE_MK2_ABI_VERSION    2u
#define EXE_MK2_HEADER_SIZE    40u

#define EXE_LOAD_BASE   0x0100u /* logical load address           */
#define EXE_STACK_TOP   0xE000u /* initial SP; stack grows down   */
#define EXE_MIN_STACK_SIZE 0x0002u

/* Zones (header offset 20h, Mk2 only; architecture 2.7.6): up to four
 * named runs of consecutive logical pages 1..6 of the program's own
 * mapping.  A DATA zone shows pieces of the program's extended-memory
 * objects; a CODE zone shows the program's CODE segments.  The id (1..4)
 * is the byte's index plus one; the build files name the zone and fix its
 * address, the header carries only the page run.  One byte per zone:
 *
 *   bits 0-2  first logical page, 1..6
 *   bits 3-5  page count, 1..6 (first + count <= 7)
 *   bits 6-7  use: EXE_ZONE_USE_DATA or EXE_ZONE_USE_CODE; 0 only in an
 *             all-zero byte (no zone); 3 is invalid
 *
 * Zones are pairwise disjoint and hold no stack byte and not the entry.
 * A board without zones (Zephyr-80) takes four zero bytes. */
#define EXE_ZONES_MAX      4u
#define EXE_ZONE_FIRST(b)  ((uint8_t)((b) & 7u))
#define EXE_ZONE_COUNT(b)  ((uint8_t)(((b) >> 3) & 7u))
#define EXE_ZONE_USE(b)    ((uint8_t)((b) >> 6))
#define EXE_ZONE_USE_DATA  1u
#define EXE_ZONE_USE_CODE  2u

/* Segment kinds.  `DATA` segments become extended-memory objects owned by
 * the process (architecture 4.8/6.7); `FAR_CODE` segments are linked
 * at 8000h and loaded into the aperture slice of an auxiliary bank, one
 * per bank, and executed in place through the mode-10 aperture (7.2):
 * the largest far-code segment is the 16 KiB aperture. */
#define EXE_SEG_KIND_FAR_CODE 1u
#define EXE_SEG_KIND_DATA     2u

/* Mk2 segment kinds: `DATA` (2) as above, an unbound blob or bound to a
 * DATA zone; `CODE` (3) is linked at its CODE zone's base and runs there
 * through the view the loader prepares for it.  FAR_CODE does not exist
 * on Mk2. */
#define EXE_SEG_KIND_CODE     3u

/* Segment-row flags (row offset 06).  A `DATA` row at most 16 KiB (image
 * + BSS) may be `MAPPABLE`: the loader places it in the aperture slice of
 * an auxiliary bank, so its image is at 8000h exactly where a `DATAn=`
 * source linked it, and the object it creates is
 * mappable - the caller reaches the data with plain pointers while the
 * aperture is open, and by handle otherwise.  A mappable segment occupies
 * a whole auxiliary bank's aperture like a far-code segment, so the two
 * compete for the free banks.  Any other value, or the flag on any other
 * row, is EXE_EXEC_ERR_SEGMENT (packer and loader). */
#define EXE_SEG_FLAG_MAPPABLE 0x0001u

/* Container limits.  The feasibility check uses the slot total: an
 * auxiliary object is contiguous in one bank, a data segment occupies at
 * most the four non-aperture slots of its bank, a far-code segment at
 * most the two aperture slots of its bank, and the child's primary bank
 * can never hold auxiliary slots, so a container is bounded by five
 * banks' worth; the packer enforces the same ceiling on the host. */
#define EXE_MAX_SEGMENTS    8u
#define EXE_MAX_TOTAL_SLOTS 20u
#define EXE_SEG_SLOT_SIZE   0x2000u /* one auxiliary slot          */
#define EXE_SEG_MAX_SIZE    0x8000u /* image + BSS, the largest object */
#define EXE_SEG_MAX_FAR_SIZE 0x4000u /* image + BSS, the aperture slice */

/* Mk2 limits: a segment's image + BSS is at most 65535 bytes (a bound one
 * at most its zone's width) and the header's page total, the sum of each
 * segment's whole 8 KiB pages, at most 8 * 16. */
#define EXE_SEG_MAX_BYTES      0xFFFFu
#define EXE_MAX_SEGMENT_PAGES  128u

#if defined(KOS_BOARD_MK2)
/* On-disk Mk2 header, little-endian, packed. */
struct exe_header {
	uint8_t  magic[4];
	uint8_t  format_version;
	uint8_t  abi_version;
	uint8_t  flags;
	uint8_t  board;
	uint16_t header_size;
	uint8_t  segment_count;
	uint8_t  total_segment_pages;
	uint16_t image_size;
	uint16_t bss_size;
	uint16_t entry_offset;
	uint16_t stack_size;
	uint32_t segment_table_offset;
	uint32_t primary_payload_offset;
	uint32_t file_size;
	uint8_t  zones[4];
	uint16_t stack_top;
	uint16_t reserved;
};

/* One Mk2 segment-table row, little-endian, packed. */
struct exe_segment {
	uint8_t  id;
	uint8_t  kind;
	uint16_t image_size;
	uint16_t bss_size;
	uint8_t  zone;
	uint8_t  flags;
	uint32_t payload_offset;
	uint16_t link_base;
	uint16_t reserved;
};
#else
/* On-disk header, little-endian, packed. */
struct exe_header {
	uint8_t  magic[4];
	uint8_t  format_version;
	uint8_t  abi_version;
	uint8_t  flags;
	uint8_t  board;
	uint16_t header_size;
	uint8_t  segment_count;
	uint8_t  total_segment_slots;
	uint16_t image_size;
	uint16_t bss_size;
	uint16_t entry_offset;
	uint16_t stack_size;
	uint32_t segment_table_offset;
	uint32_t primary_payload_offset;
	uint32_t file_size;
	uint8_t  zones[4];
};

/* One segment-table row, little-endian, packed. */
struct exe_segment {
	uint8_t  id;
	uint8_t  kind;
	uint16_t image_size;
	uint16_t bss_size;
	uint16_t flags;
	uint32_t payload_offset;
	uint32_t reserved1;
};
#endif

#if defined(__SDCC) && defined(KOS_BOARD_MK2)
_Static_assert(sizeof(struct exe_header) == EXE_MK2_HEADER_SIZE,
	       "Mk2 EXE header must be 40 bytes");
_Static_assert(__builtin_offsetof(struct exe_header,
				   total_segment_pages) == 0x0B &&
	       __builtin_offsetof(struct exe_header, zones) == 0x20 &&
	       __builtin_offsetof(struct exe_header, stack_top) == 0x24 &&
	       __builtin_offsetof(struct exe_header, reserved) == 0x26,
	       "Mk2 EXE header offsets");
_Static_assert(__builtin_offsetof(struct exe_header, image_size) == 0x0C &&
	       __builtin_offsetof(struct exe_header, stack_size) == 0x12 &&
	       __builtin_offsetof(struct exe_header,
				   segment_table_offset) == 0x14 &&
	       __builtin_offsetof(struct exe_header, file_size) == 0x1C,
	       "Mk2 EXE header keeps the format-3 offsets");
_Static_assert(sizeof(struct exe_segment) == EXE_SEGMENT_ENTRY_SIZE,
	       "Mk2 EXE segment row must be 16 bytes");
_Static_assert(__builtin_offsetof(struct exe_segment, image_size) == 0x02 &&
	       __builtin_offsetof(struct exe_segment, bss_size) == 0x04 &&
	       __builtin_offsetof(struct exe_segment, zone) == 0x06 &&
	       __builtin_offsetof(struct exe_segment, flags) == 0x07 &&
	       __builtin_offsetof(struct exe_segment, payload_offset) == 0x08 &&
	       __builtin_offsetof(struct exe_segment, link_base) == 0x0C &&
	       __builtin_offsetof(struct exe_segment, reserved) == 0x0E,
	       "Mk2 EXE segment row offsets");
#elif defined(__SDCC)
_Static_assert(sizeof(struct exe_header) == EXE_HEADER_SIZE,
	       "EXE header must be 36 bytes");
_Static_assert(sizeof(struct exe_segment) == EXE_SEGMENT_ENTRY_SIZE,
	       "EXE segment row must be 16 bytes");
_Static_assert(__builtin_offsetof(struct exe_header, magic) == 0x00,
	       "EXE magic offset");
_Static_assert(__builtin_offsetof(struct exe_header, format_version) == 0x04,
	       "EXE format_version offset");
_Static_assert(__builtin_offsetof(struct exe_header, abi_version) == 0x05,
	       "EXE abi_version offset");
_Static_assert(__builtin_offsetof(struct exe_header, flags) == 0x06,
	       "EXE flags offset");
_Static_assert(__builtin_offsetof(struct exe_header, board) == 0x07,
	       "EXE board offset");
_Static_assert(__builtin_offsetof(struct exe_header, header_size) == 0x08,
	       "EXE header_size offset");
_Static_assert(__builtin_offsetof(struct exe_header, segment_count) == 0x0A,
	       "EXE segment_count offset");
_Static_assert(__builtin_offsetof(struct exe_header,
				   total_segment_slots) == 0x0B,
	       "EXE total_segment_slots offset");
_Static_assert(__builtin_offsetof(struct exe_header, image_size) == 0x0C,
	       "EXE image_size offset");
_Static_assert(__builtin_offsetof(struct exe_header, bss_size) == 0x0E,
	       "EXE bss_size offset");
_Static_assert(__builtin_offsetof(struct exe_header, entry_offset) == 0x10,
	       "EXE entry_offset offset");
_Static_assert(__builtin_offsetof(struct exe_header, stack_size) == 0x12,
	       "EXE stack_size offset");
_Static_assert(__builtin_offsetof(struct exe_header,
				   segment_table_offset) == 0x14,
	       "EXE segment_table_offset offset");
_Static_assert(__builtin_offsetof(struct exe_header,
				   primary_payload_offset) == 0x18,
	       "EXE primary_payload_offset offset");
_Static_assert(__builtin_offsetof(struct exe_header, file_size) == 0x1C,
	       "EXE file_size offset");
_Static_assert(__builtin_offsetof(struct exe_header, zones) == 0x20,
	       "EXE zones offset");
_Static_assert(sizeof(((struct exe_header *)0)->zones) == EXE_ZONES_MAX,
	       "EXE zones holds one byte per zone id");
_Static_assert(__builtin_offsetof(struct exe_segment, id) == 0x00,
	       "EXE segment id offset");
_Static_assert(__builtin_offsetof(struct exe_segment, kind) == 0x01,
	       "EXE segment kind offset");
_Static_assert(__builtin_offsetof(struct exe_segment, image_size) == 0x02,
	       "EXE segment image_size offset");
_Static_assert(__builtin_offsetof(struct exe_segment, bss_size) == 0x04,
	       "EXE segment bss_size offset");
_Static_assert(__builtin_offsetof(struct exe_segment, flags) == 0x06,
	       "EXE segment flags offset");
_Static_assert(__builtin_offsetof(struct exe_segment, payload_offset) == 0x08,
	       "EXE segment payload_offset offset");
#endif /* __SDCC */

/* --- load result codes ------------------------------------------------ */

/* process_exec() returns EXE_EXEC_OK after the child ran and exited (the
 * child's status is delivered through the out parameter), or one of the
 * negative codes below.  Every format boundary has a distinct code so
 * target acceptance can assert the exact rejection without inspecting
 * console text; the numeric values are internal and mirrored by
 * tools/exepack.py. */
#define EXE_EXEC_OK            0
#define EXE_EXEC_ERR_ARG       (-0x21) /* invalid API argument         */
#define EXE_EXEC_ERR_ROMFS     (-0x22) /* lookup/read failed           */
#define EXE_EXEC_ERR_TYPE      (-0x23) /* entry is not a EXE           */
#define EXE_EXEC_ERR_NOSPACE   (-0x24) /* no free slot/bank/aux space  */
#define EXE_EXEC_ERR_READ      (-0x25) /* payload read/copy failed     */
#define EXE_EXEC_ERR_MAGIC     (-0x31)
#define EXE_EXEC_ERR_FORMAT    (-0x32) /* format_version field         */
#define EXE_EXEC_ERR_ABI       (-0x33) /* abi_version field            */
#define EXE_EXEC_ERR_FLAGS     (-0x34) /* flags field                  */
#define EXE_EXEC_ERR_BOARD     (-0x35) /* built for another board      */
#define EXE_EXEC_ERR_HEADER    (-0x36) /* header_size field            */
#define EXE_EXEC_ERR_IMAGE     (-0x38) /* zero image                   */
#define EXE_EXEC_ERR_FILESIZE  (-0x39) /* file_size field mismatch     */
#define EXE_EXEC_ERR_ENTRY     (-0x3A) /* entry outside the image (Mk2: or in a zone) */
#define EXE_EXEC_ERR_STACK     (-0x3B) /* stack_size < 2 (Mk2: or stack_top > E000h) */
#define EXE_EXEC_ERR_IMAGE_END (-0x3C) /* image reaches E000h (Mk2: the stack base) */
#define EXE_EXEC_ERR_BSS_END   (-0x3D) /* BSS reaches E000h (Mk2: the stack base) */
#define EXE_EXEC_ERR_COLLISION (-0x3E) /* BSS/image overlaps the stack (Mk2: stack below 0100h) */
#define EXE_EXEC_ERR_SEG_SLOTS (-0x3F) /* segment count/slot (Mk2: page) total */
#define EXE_EXEC_ERR_SEG_TABLE (-0x40) /* table outside the file       */
#define EXE_EXEC_ERR_SEGMENT   (-0x41) /* invalid segment row          */
#define EXE_EXEC_ERR_SEG_KIND  (-0x42) /* unknown/unsupported kind     */
#define EXE_EXEC_ERR_ZONE      (-0x43) /* zone bytes or a row's zone binding, or any zone on Zephyr-80 */

/* Validated primary geometry of one EXE file (absolute logical
 * addresses). */
struct exe_geometry {
	uint16_t image_size; /* bytes copied to EXE_LOAD_BASE      */
	uint16_t bss_size;   /* zero bytes after the image         */
	uint16_t entry;      /* EXE_LOAD_BASE + entry_offset       */
	uint16_t stack_size;
	uint16_t stack_base; /* stack top - stack_size             */
#if defined(KOS_BOARD_MK2)
	uint16_t stack_top;  /* the header's stack_top             */
#endif
};

/* The one up-front feasibility check: validate the header against the
 * complete file size.  Returns 0 or one of the EXE_EXEC_ERR_* codes
 * above.  `file_size` is the source FILE's size; the header must describe
 * the file exactly, and the segment table and primary payload must lie
 * inside it.  No global state is touched on failure. */
int exe_validate_header(const struct exe_header *header, uint32_t file_size,
			struct exe_geometry *out);

#if defined(KOS_BOARD_MK2)
/* Every row of a validated header's segment table, checked before anything
 * is reserved (the packer proves the same rules on the host): ids 1..N, a
 * known kind, a nonempty image + BSS of at most EXE_SEG_MAX_BYTES, no
 * flags or reserved bits, a payload inside the file that overlaps neither
 * the header, the table, the primary payload nor another row's payload, a
 * CODE row bound to a declared CODE zone and a DATA row unbound (zone 0,
 * link_base 0) or bound to a declared DATA zone, a bound row linked at its
 * zone's base and no wider than it, and the header's page total.  Returns
 * 0 or EXE_EXEC_ERR_SEGMENT / _SEG_KIND / _ZONE / _SEG_SLOTS. */
int exe_validate_segments(const struct exe_header *header,
			  const struct exe_segment *rows);
#else
/* Protective bounds for one segment-table row, checked before it is
 * allocated or copied (the packer proves the same geometry on the host).
 * Returns 0 or EXE_EXEC_ERR_SEGMENT / EXE_EXEC_ERR_SEG_KIND. */
int exe_validate_segment(const struct exe_segment *segment,
			 uint32_t file_size);
#endif

#endif /* KONAOS_EXE_H */
