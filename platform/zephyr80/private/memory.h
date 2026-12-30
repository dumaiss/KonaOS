/* Layout ownership: kernel boot initializes mirrors and permanent page0/common
 * regions; lifecycle owns process images; DAT/IRQ/driver gates own reserved
 * stacks. Sizes below are reservations, not measured call-chain maxima.
 * KOS_DAT_ENTRIES is eight per context (hardware.h), sixteen slots total. */

/* Zephyr-80 memory-map constants (C visible).
 *
 * The common page (architecture 2.7.2): DAT entries 7 and 15 name the
 * same SRAM page, so logical E000h-FFFFh is the same memory in the system
 * and the working bank. Common memory includes DAT state (see memory.inc).
 * Keep this file
 * value-identical with memory.inc (parity-tested).
 */

#ifndef ZEPHYR80_MEMORY_H
#define ZEPHYR80_MEMORY_H

/* The low entry stubs every page-0 image carries (0000h-00FFh). */
#define KOS_PAGE_ZERO_END           0x0100u
#define KOS_NMI_ENTRY               0x0066u
/* The view vector (RST 28h): JP kos_view_entry in every program
 * page-0 image (kernel/memory/view_ops.asm). */
#define KOS_VIEW_VECTOR             0x0028u

/* The system DAT after the boot: entry 0 the system page-0 image (a
 * caller's page 0 for a syscall crossing), entries 1-2 fixed nucleus pages,
 * entries 3-4 prepared CODE, entries 5-6 DATA or copy windows,
 * and entry 7 the common page (see memory.inc). */
#define KOS_NUCLEUS_BASE            0x2000u
#define KOS_NUCLEUS_END             0x6000u
#define KOS_NUCLEUS_FIRST_ENTRY     1u
#define KOS_NUCLEUS_ENTRIES         2u
#define KOS_SYSTEM_PAGE0            0x80u
#define KOS_NUCLEUS_FIRST_PAGE      0x81u
#define KOS_COMMON_PAGE             0xFFu

/* Image pages, counted from the first page of the image, wherever that is
 * (kos_image_first): 00h-07h startup and fixed backing, 08h-16h the movable
 * groups and drivers, then the recovery store. */
#define KOS_ROM_IMAGE_SIZE          0x80000u
#define KOS_ROM_IMAGE_PAGES         0x08u
#define KOS_ROMFS_FIRST_PAGE        0x17u
#define KOS_ROMFS_PAGE_COUNT        37u
#define KOS_ROMFS_WINDOW_SIZE       0x2000u
#define KOS_ROMFS_CAPACITY          0x4A000u
#define KOS_ROMFS_STAGING_SIZE      128u

/* The image header in the first page, written by tools/pack_image.py and
 * read by the boot loader (docs/boot.md). Offsets from KOS_IMAGE_HEADER. */
#define KOS_IMAGE_HEADER            0x00E0u
#define KOS_IMAGE_HEADER_SIZE       0x20u
#define KOS_IMAGE_FORMAT            6u
#define KOS_IMAGE_PAGES             7u
#define KOS_IMAGE_CRC               8u
#define KOS_IMAGE_VERSION           10u
#define KOS_IMAGE_IOC_LEVEL         13u
#define KOS_IMAGE_LABEL             14u
#define KOS_IMAGE_CHECK             30u
#define KOS_IMAGE_MAX_PAGES         60u
/* An image that starts in SRAM, or waits there for the loader, begins here. */
#define KOS_IMAGE_RAM               0xC3u
/* "KLOAD" and the version of its entry for kflash, in flash page 00h. */
#define KOS_LOADER_MARK             0x0070u
/* The flash page of the settings. No image and no update touches it. */
#define KOS_SETTING_PAGE            0x3Eu

/* SRAM page pairs for the boot-installed CODE groups in entries 3–4. */
#define KOS_VFS_FIRST_PAGE          0x83u
#define KOS_SERVICES_FIRST_PAGE     0x85u
#define KOS_LOADER_FIRST_PAGE       0x87u
#define KOS_XMEM_BOOT_PAGE          0x89u

/* Fixed driver-call stack below ISR stack; IPC may use per-driver private stacks. */
#define KOS_DRIVER_STACK_BASE       0x5D00u
#define KOS_DRIVER_STACK_TOP        0x5F00u
#define KOS_DRIVER_STACK_SIZE       0x0200u

/* The system bank's ISR stack: the top of logical page 2. */
#define KOS_IRQ_ISR_STACK_BASE      0x5F00u
#define KOS_IRQ_ISR_STACK_TOP       0x6000u
#define KOS_IRQ_ISR_STACK_SIZE      0x0100u

/* The common page and its packed-run ceiling. */
#define KOS_COMMON_BASE             0xE000u
#define KOS_COMMON_CEILING          0x0C00u
#define KOS_STACK_INIT_SP           0x0000u
#define KOS_GATE_STACK_SIZE         384u

/* The real-time interrupt's vector and its idle RETN. */
#define KOS_RT_VECTOR               0xEF08u
#define KOS_RT_IDLE                 0xEF0Bu

/* DAT state: the bank mirrors, the control mirror and the identity of
 * the image the working bank holds. */
#define KOS_DAT_STATE_BASE          0xEF10u
#define KOS_DAT_SYSTEM              0xEF10u
#define KOS_DAT_WORKING             0xEF18u
#define KOS_DAT_CONTROL             0xEF20u
#define KOS_DAT_CACHED              0xEF21u
#define KOS_DAT_STATE_SIZE          0x0013u

/* The screen place EF40h..EF6Fh belongs to the desktop and the programs
 * below its bar (abi/kos/screen.h). */

/* The nucleus's copy windows: two system entries it remaps to move bytes
 * between pages (an object, a caller's buffer, a program image) without
 * staging them.  No interrupt path uses them. */
#define KOS_DAT_COPY_SRC_ENTRY      5u
#define KOS_DAT_COPY_SRC_BASE       0xA000u
#define KOS_DAT_COPY_DST_ENTRY      6u
#define KOS_DAT_COPY_DST_BASE       0xC000u

#endif /* ZEPHYR80_MEMORY_H */
