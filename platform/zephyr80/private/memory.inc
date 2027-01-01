; Layout ownership: boot seeds permanent pages/mirrors; lifecycle owns process
; images, crossing engines own stacks. Sizes are reservations, not whole-path
; stack bounds. KOS_DAT_ENTRIES (hardware.inc) is eight per context, sixteen total.

; -----------------------------------------------------------------------------
; Zephyr-80 memory-map constants (assembly visible).
;
; The common page (architecture 2.7.2): DAT entries 7 and 15 name the same
; SRAM page, so logical E000h-FFFFh is the same memory in the system and
; the working bank. DAT state holds the software mirrors of both banks and the control
; register, and the identity of the image the working bank holds.  IM2
; vector-page and IRQ transition constants live in irq.inc.
;
; Keep this file value-identical with memory.h (parity-tested).
; -----------------------------------------------------------------------------

; The low entry stubs every page-0 image carries (0000h-00FFh).
KOS_PAGE_ZERO_END       = 0x0100
KOS_NMI_ENTRY           = 0x0066
; The view vector (RST 28h): JP kos_view_entry in every program
; page-0 image (kernel/memory/view_ops.asm).
KOS_VIEW_VECTOR         = 0x0028

; The system DAT after the boot (architecture 2.7.6): entry 0 the system
; page-0 image (a caller's page 0 for a syscall crossing), entries 1-2 fixed
; nucleus pages, entries 3-4 prepared CODE, entries 5-6 DATA or copy
; windows, and entry 7 the common page.  The nucleus links
; inside KOS_NUCLEUS_BASE-
; KOS_NUCLEUS_END; SRAM KOS_NUCLEUS_FIRST_PAGE + n backs its logical page
; KOS_NUCLEUS_FIRST_ENTRY + n.
KOS_NUCLEUS_BASE        = 0x2000
KOS_NUCLEUS_END         = 0x6000
KOS_NUCLEUS_FIRST_ENTRY = 1
KOS_NUCLEUS_ENTRIES     = 2
KOS_SYSTEM_PAGE0        = 0x80
KOS_NUCLEUS_FIRST_PAGE  = 0x81
KOS_XMEM_BOOT_PAGE       = 0x89
KOS_COMMON_PAGE         = 0xFF

; Image pages, counted from the first page of the image, wherever that is
; (_kos_image_first, boot/start.asm). 00h-07h carry startup and fixed
; backing, 08h-16h the movable groups and drivers, and the recovery store
; is last. An image has at most 60 pages: so many lie in SRAM between the
; fixed pages and the common page, where the boot loader can start it too.
KOS_ROM_IMAGE_SIZE      = 0x80000
KOS_ROM_IMAGE_PAGES     = 0x08
KOS_ROMFS_FIRST_PAGE    = 0x17
KOS_ROMFS_PAGE_COUNT    = 37
KOS_ROMFS_WINDOW_SIZE   = 0x2000
KOS_ROMFS_CAPACITY      = 0x4A000
KOS_ROMFS_STAGING_SIZE  = 128

; The image header in the first page, written by tools/pack_image.py and
; read by the boot loader (docs/boot.md). Offsets from KOS_IMAGE_HEADER.
KOS_IMAGE_HEADER        = 0x00E0
KOS_IMAGE_HEADER_SIZE   = 0x20
KOS_IMAGE_FORMAT        = 6
KOS_IMAGE_PAGES         = 7
KOS_IMAGE_CRC           = 8
KOS_IMAGE_VERSION       = 10
KOS_IMAGE_IOC_LEVEL     = 13
KOS_IMAGE_LABEL         = 14
KOS_IMAGE_CHECK         = 30
KOS_IMAGE_MAX_PAGES     = 60
; An image that starts in SRAM, or waits there for the loader, begins here.
KOS_IMAGE_RAM           = 0xC3
; "KLOAD" and the version of its entry for kflash, in flash page 00h.
KOS_LOADER_MARK         = 0x0070
; The flash page of the settings. No image and no update touches it.
KOS_SETTING_PAGE        = 0x3E

; SRAM page pairs for the boot-installed CODE groups in entries 3–4.
KOS_VFS_FIRST_PAGE      = 0x83
KOS_SERVICES_FIRST_PAGE = 0x85
KOS_LOADER_FIRST_PAGE   = 0x87

; Fixed driver-call stack below ISR stack; IPC may use per-driver private stacks.
KOS_DRIVER_STACK_BASE   = 0x5D00
KOS_DRIVER_STACK_TOP    = 0x5F00
KOS_DRIVER_STACK_SIZE   = 0x0200

; The system bank's ISR stack: the top of logical page 2, a nucleus page.
KOS_IRQ_ISR_STACK_BASE  = 0x5F00
KOS_IRQ_ISR_STACK_TOP   = 0x6000
KOS_IRQ_ISR_STACK_SIZE  = 0x0100

; The common page.  The packed _COMMON + _COMMON_DATA run starts at
; KOS_COMMON_BASE and may not exceed KOS_COMMON_CEILING bytes.
KOS_COMMON_BASE         = 0xE000
KOS_COMMON_CEILING      = 0x0C00

; Common boot/runtime stack: FE88h-FFFFh, grown down from FFFFh (initial
; SP 0000h), above the IRQ transition reservation (irq.inc).
KOS_STACK_INIT_SP       = 0x0000

; The syscall gate stack in the common data area.
KOS_GATE_STACK_SIZE     = 384

; The real-time interrupt: 0066h of every page-0 image jumps to the
; vector, a JP to the owner's handler or to the idle RETN after it.
KOS_RT_VECTOR           = 0xEF08
KOS_RT_IDLE             = 0xEF0B

; DAT state.  The mirrors are written before every mapper OUT, so they
; always describe the mapping in force or the one the next OUT installs.
;   KOS_DAT_SYSTEM    entries 0-7, one page byte each
;   KOS_DAT_WORKING   entries 8-15
;   KOS_DAT_CONTROL   the control register
;   KOS_DAT_CACHED    the 8-byte image the working bank holds, or a high
;                     byte of 0 once an entry differs from every image
KOS_DAT_STATE_BASE      = 0xEF10
KOS_DAT_SYSTEM          = 0xEF10
KOS_DAT_WORKING         = 0xEF18
KOS_DAT_CONTROL         = 0xEF20
KOS_DAT_CACHED          = 0xEF21
KOS_DAT_STATE_SIZE      = 0x0013

; The nucleus's copy windows: two system entries it remaps to move bytes
; between pages (an object, a caller's buffer, a program image) without
; staging them.  No interrupt path uses them.
KOS_DAT_COPY_SRC_ENTRY  = 5
KOS_DAT_COPY_SRC_BASE   = 0xA000
KOS_DAT_COPY_DST_ENTRY  = 6
KOS_DAT_COPY_DST_BASE   = 0xC000
