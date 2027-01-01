	.module p3_c2
	.include "hardware.inc"
	.include "memory.inc"
	.include "map_ops.inc"

	.area _C2_BOOT (ABS)
	.org 0x0100
c2_establish::
	ld	hl,#c2_seed
	ld	bc,#0
1$:
	ld	a,(hl)
	out	(c),a
	inc	hl
	inc	c
	ld	a,c
	cp	#16
	jr	nz,1$
	KOS_MAP_SYSTEM
	ld	hl,#c2_seed
	ld	de,#KOS_DAT_SYSTEM
	ld	bc,#16
	ldir
c2_established::
	halt
	.area _C2_CONSTANTS (ABS)
	.org 0x0140
c2_seed::
	.db	KOS_SYSTEM_PAGE0,KOS_NUCLEUS_FIRST_PAGE,KOS_NUCLEUS_FIRST_PAGE+1
	.db	KOS_VFS_FIRST_PAGE,KOS_VFS_FIRST_PAGE+1,0x85,0x86,KOS_COMMON_PAGE
	.db	0x90,0x91,0x92,0x93,0x94,0x95,0x96,KOS_COMMON_PAGE

	.area _COMMON
c2_work_gate::
	KOS_MAP_SYSTEM
	call	c2_fixed
	ld	a,#KOS_DAT_CTL_WORKING
	KOS_DAT_SELECT
c2_work_done::
	halt

	.area _CODE
c2_fixed::
	call	c2_near
	ret
c2_near::
	ld	hl,#0x2C21
	ret
