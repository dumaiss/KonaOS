; -----------------------------------------------------------------------------
; The code that owns the machine after kflash or kboot gave up KonaOS
; (docs/loader.md).
;
; The program copies _mover_start.._mover_end to the start of one page,
; writes the list of the image's pages at MOVER_LIST, and maps that page at
; all eight places of a takeover. Entry is 0000h there. The code moves itself
; to SRAM page FFh, which belongs to nobody now, brings the scattered pages
; of the image together from page KOS_IMAGE_RAM on, and starts what
; mover_target names: the image itself, or the boot loader, which writes it
; to flash. Both get register I = KOS_IMAGE_RAM.
;
; A page of the image may lie where another one has to go. Then the two
; change places, so nothing is written over before it was moved.
; -----------------------------------------------------------------------------

	.module mover
	.include "hardware.inc"
	.include "memory.inc"

	.globl	_mover_start, _mover_end, _mover_crc
	.globl	_mover_table

RUN		= 0xE000
MOVER_LIST	= 0x0400	; target, number of pages, their page numbers
target		= RUN + MOVER_LIST
count		= RUN + MOVER_LIST + 1
pages		= RUN + MOVER_LIST + 2

SRC		= 0x8000
SRC_ENTRY	= 4
DST		= 0xA000
DST_ENTRY	= 5

	.area	_CODE

_mover_start::
	di
	ld	bc,#15			; entry 7 of the working bank
	ld	a,#KOS_COMMON_PAGE
	out	(c),a
	ld	hl,#0
	ld	de,#RUN
	ld	bc,#0x0800
	ldir
	jp	RUN + (moved - _mover_start)
moved:
	ld	bc,#7
	ld	a,#KOS_COMMON_PAGE
	out	(c),a			; the same page in the system bank
	ld	a,#KOS_DAT_CTL_SYSTEM
	ld	bc,#KOS_DAT_CONTROL_PORT
	out	(c),a
	ld	sp,#0

	ld	ix,#pages
	ld	a,(count)
	ld	b,a			; B = pages to go
	ld	c,#KOS_IMAGE_RAM	; C = where the next one belongs
next_page:
	ld	a,(ix)
	cp	c
	jr	z,page_done
	push	bc
	ld	d,a			; D = where it is
	ld	e,c
	ld	bc,#SRC_ENTRY
	out	(c),a
	ld	bc,#DST_ENTRY
	out	(c),e
	pop	bc
	push	bc
	; Does a later page of the image lie at the destination?
	push	ix
	pop	hl
	ld	a,c
search:
	dec	b
	jr	z,copy_page
	inc	hl
	cp	(hl)
	jr	nz,search
	ld	(hl),d			; it goes where this one was
	ld	hl,#SRC
	ld	de,#DST
swap_byte:
	ld	a,(de)
	ld	c,(hl)
	ld	(hl),a
	ld	a,c
	ld	(de),a
	inc	e
	inc	l
	jr	nz,swap_byte
	inc	d
	inc	h
	ld	a,h
	cp	#>(SRC + KOS_DAT_PAGE_SIZE)
	jr	nz,swap_byte
	jr	moved_page
copy_page:
	ld	hl,#SRC
	ld	de,#DST
	ld	bc,#KOS_DAT_PAGE_SIZE
	ldir
moved_page:
	pop	bc
page_done:
	inc	ix
	inc	c
	djnz	next_page

	; Without a loader the image starts from RAM; the flash stays as it is.
	ld	a,(target)
	cp	#KOS_IMAGE_RAM
	jr	z,start
	ld	bc,#SRC_ENTRY
	out	(c),a
	ld	hl,#SRC + KOS_LOADER_MARK
	ld	de,#RUN + (mark - _mover_start)
	ld	b,#6
check_mark:
	ld	a,(de)
	cp	(hl)
	ld	a,#KOS_IMAGE_RAM
	jr	nz,start
	inc	hl
	inc	de
	djnz	check_mark
	xor	a,a			; flash page 00h
start:
	ld	d,a
	ld	a,#KOS_IMAGE_RAM
	ld	i,a
	ld	bc,#0
	out	(c),d
	jp	0
mark:
	.ascii	"KLOAD"
	.db	1
_mover_end::

; ----------------------------------------------------------------------
; unsigned mover_crc(const unsigned char *data, unsigned crc)
; HL = data at a multiple of 256, DE = the value so far; returned in DE.
; Adds 256 bytes. The table holds 256 high bytes, then 256 low bytes.
; ----------------------------------------------------------------------
_mover_crc::
	ld	a,(_mover_table)
	ld	b,a
crc_byte:
	ld	a,(hl)
	xor	a,d
	ld	c,a
	ld	a,(bc)
	xor	a,e
	ld	d,a
	inc	b
	ld	a,(bc)
	ld	e,a
	dec	b
	inc	l
	jp	nz,crc_byte
	ret
