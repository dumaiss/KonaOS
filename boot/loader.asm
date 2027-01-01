; -----------------------------------------------------------------------------
; The KonaOS boot loader and its recovery monitor (docs/loader.md).
;
; One 8 KiB page, flash page 00h. It starts the KonaOS image in flash page
; 01h, or talks to a terminal on SIO0 channel B at 115200 8N1. It uses no
; interrupts, card, screen, keyboard or IOC, and no code of KonaOS.
;
; Reset runs it from flash without a stack. It copies itself to SRAM at the
; same address and goes on there, since the flash cannot be read while it is
; erased or written. It never writes flash page 00h.
;
; Memory, system bank only:
;
;   entry 0  0000h  this code, first flash page 00h, then SRAM page 80h
;   entry 1  2000h  SRAM page 81h: tables, buffer, variables, stack
;   entry 2  4000h  flash page 02h, whose 5555h takes flash commands
;   entry 3  6000h  flash page 01h, whose 6AAAh does (the chip sees 2AAAh)
;   entry 4  8000h  window: source
;   entry 5  A000h  window: destination
;   entry 7  E000h  SRAM page FFh: the last instructions before an image
;
; An image from the PC lies in SRAM pages C3h-FEh. The start code of KonaOS
; copies to pages below them, so an image can also run from there.
; -----------------------------------------------------------------------------

	.module loader
	.include "hardware.inc"
	.include "memory.inc"

LOADER_PAGE	= 0x80
WORK_PAGE	= 0x81
FLASH_IMAGE	= 0x01		; the first page of the installed image
RAM_IMAGE	= KOS_IMAGE_RAM	; the first page of an image in RAM

SRC		= 0x8000
SRC_ENTRY	= 4
DST		= 0xA000
DST_ENTRY	= 5

CMD1		= 0x5555	; the flash command addresses
CMD2		= 0x6AAA

CRC_HIGH	= 0x2000	; the CRC table, high bytes, then low bytes
CRC_LOW		= 0x2100
BUFFER		= 0x2200	; one XMODEM block with its CRC
VARS		= 0x2700
STACK_TOP	= 0x4000
LAUNCH		= 0xE000	; the last instructions, in SRAM page FFh

ram_valid	= VARS + 0	; an image from the PC passed its checks
xm_block	= VARS + 1	; the number of the next block
xm_page		= VARS + 2	; where it goes: page of the image
xm_offset	= VARS + 3	;   and offset in the page
xm_errors	= VARS + 5	; errors in a row
xm_size		= VARS + 6	; the 128-byte pieces of this block
fl_block	= VARS + 7	; the 4 KiB block being written
fl_blocks	= VARS + 8	; blocks of the image
fl_written	= VARS + 9	; blocks that differed
entry_page	= VARS + 10	; register I as it was at the start

SOH		= 0x01
STX		= 0x02
EOT		= 0x04
ACK		= 0x06
NAK		= 0x15
CAN		= 0x18
ESC		= 0x1B
CR		= 0x0D
LF		= 0x0A

	.area	_LOADER (ABS)
	.org	0x0000

; ---- reset: from flash, no stack ---------------------------------------------

	di
	im	1
	jp	start

	.org	0x0038
	jp	0

; The IOC keeps the real-time clock stopped after a reset. An NMI all the
; same goes back, from SRAM also while the flash is busy.
	.org	0x0066
	retn

; kflash looks for this before it hands an image over (docs/loader.md).
	.org	KOS_LOADER_MARK
	.ascii	"KLOAD"
	.db	1

	.org	0x0080
boot_map:
	.db	0x00, WORK_PAGE, 0x02, 0x01, FLASH_IMAGE, LOADER_PAGE, 0x82, 0xFF

; In mapped mode (command R, kflash) this writes entries that are in force.
; BC, HL, A change here; I stays until it has been read below.
start:
	ld	hl,#boot_map
	ld	bc,#0			; the entry, and A15 = 0
map_entries:
	ld	a,(hl)
	out	(c),a
	inc	hl
	inc	c
	ld	a,c
	cp	#8
	jr	nz,map_entries
	ld	a,#KOS_DAT_CTL_SYSTEM
	ld	bc,#KOS_DAT_CONTROL_PORT
	out	(c),a
	ld	hl,#0
	ld	de,#DST
	ld	bc,#KOS_DAT_PAGE_SIZE
	ldir
	ld	a,#LOADER_PAGE
	ld	bc,#0
	out	(c),a			; the same code, now in SRAM
	ld	sp,#STACK_TOP

	ld	a,i
	ld	(entry_page),a
	xor	a,a
	ld	i,a			; R after this is an ordinary start
	ld	(ram_valid),a
	call	serial_init
	call	crc_table
	ld	hl,#text_title
	call	puts
	ld	a,(entry_page)
	cp	#RAM_IMAGE
	jr	z,update
	ld	a,#FLASH_IMAGE
	call	show_image		; carry: nothing to start
	jr	c,monitor
	ld	hl,#text_escape
	call	puts

; About 3 s for Escape: a reset can also reset the USB serial bridge, and the
; PC must open the port again. Other bytes do not shorten it.
	ld	de,#0
	ld	b,#10
wait_escape:
	in	a,(KOS_SIO0B_CTRL)
	rrca
	jr	nc,no_byte
	in	a,(KOS_SIO0B_DATA)
	cp	#ESC
	jr	z,monitor
no_byte:
	dec	de
	ld	a,d
	or	a,e
	jr	nz,wait_escape
	djnz	wait_escape
	ld	a,#FLASH_IMAGE
	jp	launch

; kflash enters with I = RAM_IMAGE and a complete image there. The user has
; agreed already. A failure leaves the image for another F.
update:
	ld	hl,#text_update
	call	puts
	ld	a,#RAM_IMAGE
	call	verify
	jp	c,monitor
	ld	a,#1
	ld	(ram_valid),a
	call	flash_check
	call	nc,flash_image
	jp	c,monitor
	jp	0			; look at the new header, then start it

; ---- the monitor --------------------------------------------------------------

monitor:
	ld	sp,#STACK_TOP
	ld	hl,#text_help
	call	puts
prompt:
	ld	sp,#STACK_TOP
	ld	hl,#text_prompt
	call	puts
next_key:
	call	getc
	cp	#0x21
	jr	c,next_key		; spaces, line ends, more Escapes
	push	af
	call	putc
	call	newline
	pop	af
	and	a,#0xDF			; capitals; ? becomes 1Fh
	ld	hl,#commands
	ld	b,#COMMAND_COUNT
find_command:
	cp	(hl)
	inc	hl
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	jr	z,run_command
	djnz	find_command
	jr	monitor
run_command:
	ld	hl,#prompt
	push	hl
	ex	de,hl
	jp	(hl)

commands:
	.db	'I
	.dw	cmd_info
	.db	'L
	.dw	cmd_load
	.db	'V
	.dw	cmd_verify
	.db	'F
	.dw	cmd_flash
	.db	'B
	.dw	cmd_boot
	.db	'X
	.dw	cmd_run
	.db	'R
	.dw	0
COMMAND_COUNT	= (. - commands) / 3

; I: what is here.
cmd_info:
	ld	hl,#text_title
	call	puts
	ld	hl,#text_chip
	call	puts
	call	flash_id
	ld	a,d
	call	put_hex
	ld	a,e
	call	put_hex
	call	newline
	ld	hl,#text_flash
	call	puts
	ld	a,#FLASH_IMAGE
	call	show_image
	ld	a,(ram_valid)
	or	a,a
	ret	z
	ld	hl,#text_ram
	call	puts
	ld	a,#RAM_IMAGE
	jp	show_image

; V: the checksum of every image that is here.
cmd_verify:
	ld	hl,#text_flash
	call	puts
	ld	a,#FLASH_IMAGE
	call	verify
	ld	a,(ram_valid)
	or	a,a
	ret	z
	ld	hl,#text_ram
	call	puts
	ld	a,#RAM_IMAGE
	jp	verify

; B: start the installed image.
cmd_boot:
	ld	a,#FLASH_IMAGE
	call	check_header
	ld	hl,#text_none
	jp	c,puts
	ld	a,#FLASH_IMAGE
	jr	launch

; X: start the image from the PC where it is.
cmd_run:
	ld	a,(ram_valid)
	or	a,a
	ld	hl,#text_load_first
	jp	z,puts
	ld	a,#RAM_IMAGE

; Start the image whose first page is A: this is the whole contract with
; KonaOS (docs/boot.md). Page A at address 0, SRAM page FFh in entry 7, I = A,
; interrupts off.
launch:
	push	af
	call	drain
	pop	af
	ld	hl,#launch_code
	ld	de,#LAUNCH
	ld	bc,#launch_end - launch_code
	ldir
	ld	i,a
	ld	bc,#0
	jp	LAUNCH
launch_code:
	out	(c),a
	jp	0
launch_end:

; ---- images ---------------------------------------------------------------------

; Map page A at the source window. BC changes.
map_source:
	ld	bc,#SRC_ENTRY
	out	(c),a
	ret

; Is there a KonaOS image from page A on? Carry: no. Its first page stays in
; the source window; A = its number of pages.
check_header:
	call	map_source
	ld	hl,#SRC + KOS_IMAGE_HEADER
	ld	de,#magic
	ld	b,#MAGIC_SIZE
check_magic:
	ld	a,(de)
	cp	(hl)
	scf
	ret	nz
	inc	de
	inc	hl
	djnz	check_magic
	ld	hl,#SRC
	ld	de,#0xFFFF
	call	crc_256			; with its own check it gives 0
	ld	a,d
	or	a,e
	scf
	ret	nz
	ld	a,(SRC + KOS_IMAGE_HEADER + KOS_IMAGE_PAGES)
	or	a,a
	scf
	ret	z
	cp	#KOS_IMAGE_MAX_PAGES + 1
	ccf
	ret

; Print what the header from page A on says. Carry: no image.
show_image:
	call	check_header
	jr	nc,show_header
	ld	hl,#text_none
	call	puts
	scf
	ret
show_header:
	push	af
	ld	hl,#text_konaos
	call	puts
	ld	hl,#SRC + KOS_IMAGE_HEADER + KOS_IMAGE_VERSION
	ld	a,(hl)
	call	put_decimal
	call	put_part
	call	put_part
	ld	a,#0x20
	call	putc
	inc	hl
	inc	hl			; the label
	ld	b,#KOS_IMAGE_CHECK - KOS_IMAGE_LABEL
show_label:
	ld	a,(hl)
	inc	hl
	cp	#0x20
	call	nc,putc
	djnz	show_label
	ld	a,#',
	call	putc
	ld	a,#0x20
	call	putc
	pop	af
	call	put_decimal
	ld	hl,#text_pages
	call	puts
	or	a,a
	ret

; .n for the next version byte.
put_part:
	ld	a,#'.
	call	putc
	inc	hl
	ld	a,(hl)
	jp	put_decimal

; Compare the checksum of the image from page A on, and tell. Carry: bad.
verify:
	push	af
	call	check_header
	pop	bc			; B = the first page
	ld	hl,#text_none
	jr	c,verify_bad
	ld	c,a			; C = pages to go
	ld	hl,(SRC + KOS_IMAGE_HEADER + KOS_IMAGE_CRC)
	push	hl
	ld	hl,#SRC + 0x100
	ld	de,#0xFFFF
verify_page:
	push	bc
	ld	a,b
	call	map_source
verify_part:
	call	crc_256
	ld	a,h
	cp	#>(SRC + KOS_DAT_PAGE_SIZE)
	jr	nz,verify_part
	pop	bc
	ld	hl,#SRC
	inc	b
	dec	c
	jr	nz,verify_page
	pop	hl
	or	a,a
	sbc	hl,de
	ld	hl,#text_good
	jr	z,puts
	ld	hl,#text_bad
verify_bad:
	call	puts
	scf
	ret

; CRC-16/CCITT, polynomial 1021h, high bit first. The value is in DE.
; Add the bytes from HL to the end of its 256. HL ends there. A, BC change.
crc_256:
	ld	b,#>CRC_HIGH
crc_256_byte:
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
	jp	nz,crc_256_byte
	inc	h
	ret

; Add B bytes from HL. A, BC, HL change.
crc_few:
	push	bc
	ld	a,(hl)
	inc	hl
	xor	a,d
	ld	c,a
	ld	b,#>CRC_HIGH
	ld	a,(bc)
	xor	a,e
	ld	d,a
	inc	b
	ld	a,(bc)
	ld	e,a
	pop	bc
	djnz	crc_few
	ret

crc_table:
	ld	l,#0
crc_entry:
	ld	d,l
	ld	e,#0
	ld	b,#8
crc_bit:
	sla	e
	rl	d
	jr	nc,crc_no_carry
	ld	a,d
	xor	a,#0x10
	ld	d,a
	ld	a,e
	xor	a,#0x21
	ld	e,a
crc_no_carry:
	djnz	crc_bit
	ld	h,#>CRC_HIGH
	ld	(hl),d
	inc	h
	ld	(hl),e
	inc	l
	jr	nz,crc_entry
	ret

; ---- the serial port -------------------------------------------------------------

serial_init:
	ld	hl,#serial_setup
	ld	bc,#(serial_setup_end - serial_setup) * 256 + KOS_SIO0B_CTRL
	otir
	ret
serial_setup:
	.db	KOS_SIO_WR0_CHANNEL_RESET
	.db	KOS_SIO_WR_SELECT_WR4, KOS_SIO_WR4_X16_1STOP_NOPARITY
	.db	KOS_SIO_WR_SELECT_WR3, KOS_SIO_WR3_RX8_NO_AUTO_ENABLES
	.db	KOS_SIO_WR_SELECT_WR5, KOS_SIO_WR5_TX8_DTR_RTS_ASSERT
	.db	KOS_SIO_WR_SELECT_WR1, KOS_SIO_WR1_INT_DISABLED
serial_setup_end:

; Print the text at HL up to its 0.
puts:
	ld	a,(hl)
	or	a,a
	ret	z
	inc	hl
	call	putc
	jr	puts

newline:
	ld	a,#CR
	call	putc
	ld	a,#LF

; Send A. A port that never gets ready does not stop the loader. Only flags
; change.
putc:
	push	bc
	push	af
	ld	bc,#0
putc_wait:
	in	a,(KOS_SIO0B_CTRL)
	and	a,#KOS_SIO_RR0_TX_EMPTY
	jr	nz,putc_ready
	dec	bc
	ld	a,b
	or	a,c
	jr	nz,putc_wait
putc_ready:
	pop	af
	out	(KOS_SIO0B_DATA),a
	pop	bc
	ret

; Let the last two characters leave the chip: KonaOS resets it.
drain:
	ld	b,#0
drain_wait:
	ex	(sp),hl
	ex	(sp),hl
	ex	(sp),hl
	ex	(sp),hl
	djnz	drain_wait
	ret

put_hex:
	push	af
	rrca
	rrca
	rrca
	rrca
	call	put_digit
	pop	af
put_digit:
	and	a,#0x0F
	add	a,#0x30
	cp	#0x3A
	jr	c,putc
	add	a,#7
	jr	putc

; A as a decimal number. HL and DE stay.
put_decimal:
	push	bc
	ld	b,#0
	ld	c,#100
	call	put_place
	ld	c,#10
	call	put_place
	pop	bc
	add	a,#0x30
	jr	putc
; B = 0: no digit so far, leave out zeros.
put_place:
	push	de
	ld	d,#0x2F
count_place:
	inc	d
	sub	a,c
	jr	nc,count_place
	add	a,c
	ld	e,a
	ld	a,d
	cp	#0x30
	jr	nz,put_place_digit
	bit	0,b
	jr	z,put_place_end
put_place_digit:
	ld	b,#1
	call	putc
put_place_end:
	ld	a,e
	pop	de
	ret

getc:
	in	a,(KOS_SIO0B_CTRL)
	rrca
	jr	nc,getc
	in	a,(KOS_SIO0B_DATA)
	ret

; A byte within B times 0.3 s. Carry: none came. B, A change.
rx_wait:
	push	hl
	ld	hl,#0
rx_poll:
	in	a,(KOS_SIO0B_CTRL)
	rrca
	jr	c,rx_byte
	dec	hl
	ld	a,h
	or	a,l
	jr	nz,rx_poll
	djnz	rx_poll
	pop	hl
	scf
	ret
rx_byte:
	pop	hl
	in	a,(KOS_SIO0B_DATA)
	or	a,a
	ret

; Read until the line is quiet for 0.3 s.
rx_quiet:
	ld	b,#1
	call	rx_wait
	jr	nc,rx_quiet
	ret

; ---- L: an image from the PC, with XMODEM ----------------------------------------
; Blocks of 1024 and 128 bytes, always with CRC. A block goes into the image
; only after its check. A sender that repeats a block gets it acknowledged.

XM_TRIES	= 20

cmd_load:
	ld	hl,#text_send
	call	puts
	ld	hl,#ram_valid
	ld	de,#ram_valid + 1
	ld	bc,#5
	ld	(hl),#0
	ldir				; block, page, offset, errors
	ld	a,#1
	ld	(xm_block),a
	jr	xm_ask

xm_error:
	call	rx_quiet
	ld	hl,#xm_errors
	inc	(hl)
	ld	a,(hl)
	cp	#XM_TRIES
	ld	hl,#text_lost
	jr	nc,xm_cancel
xm_ask:
	; Nothing stored yet: C asks for blocks with CRC. Else repeat.
	ld	hl,(xm_page)		; page and low offset
	ld	a,(xm_offset + 1)
	or	a,h
	or	a,l
	ld	a,#0x43
	jr	z,xm_reply
	ld	a,#NAK
xm_reply:
	call	putc
xm_next:
	ld	b,#10
	call	rx_wait
	jr	c,xm_error
	ld	d,#1
	cp	#SOH
	jr	z,xm_receive
	ld	d,#8
	cp	#STX
	jr	z,xm_receive
	cp	#EOT
	jp	z,xm_end
	cp	#CAN
	ld	hl,#text_stopped
	jr	z,xm_cancel
	cp	#ESC
	jr	nz,xm_error
xm_cancel:
	push	hl
	ld	a,#CAN
	call	putc
	call	putc
	call	rx_quiet
	pop	hl
	jp	puts

xm_receive:
	ld	a,d
	ld	(xm_size),a
	call	rx_block_byte
	jr	c,xm_error
	ld	e,a
	call	rx_block_byte
	jr	c,xm_error
	cpl
	cp	e
	jr	nz,xm_error
	ld	c,e			; the number of this block
	; D * 128 + 2 bytes
	ld	h,d
	ld	l,#0
	srl	h
	rr	l
	inc	hl
	inc	hl
	ex	de,hl
	ld	hl,#BUFFER
xm_byte:
	call	rx_block_byte
	jr	c,xm_error
	ld	(hl),a
	inc	hl
	dec	de
	ld	a,d
	or	a,e
	jr	nz,xm_byte

	push	bc
	ld	hl,#BUFFER
	ld	de,#0
	ld	b,#130
	ld	a,(xm_size)
	dec	a
	jr	z,xm_check
	call	crc_256
	call	crc_256
	call	crc_256
	call	crc_256
	ld	b,#2
xm_check:
	call	crc_few			; with the sender's CRC it gives 0
	pop	bc
	ld	a,d
	or	a,e
	jp	nz,xm_error
	ld	a,(xm_block)
	cp	c
	jr	z,xm_store
	dec	a
	cp	c
	ld	hl,#text_lost
	jr	nz,xm_cancel
xm_accept:
	xor	a,a
	ld	(xm_errors),a
	ld	a,#ACK
	jp	xm_reply

xm_store:
	inc	a
	ld	(xm_block),a
	ld	hl,#BUFFER
xm_piece:
	ld	a,(xm_page)
	cp	#KOS_IMAGE_MAX_PAGES
	jr	nc,xm_too_large
	add	a,#RAM_IMAGE
	ld	bc,#DST_ENTRY
	out	(c),a
	ld	de,(xm_offset)
	set	7,d			; DST = A000h
	set	5,d
	ld	bc,#128
	ldir
	res	7,d
	bit	6,d			; DST + 2000h = C000h: the next page
	jr	z,xm_same_page
	ld	d,#0
	ld	a,(xm_page)
	inc	a
	ld	(xm_page),a
xm_same_page:
	res	5,d
	ld	(xm_offset),de
	ld	a,(xm_size)
	dec	a
	ld	(xm_size),a
	jr	nz,xm_piece
	jr	xm_accept
xm_too_large:
	ld	hl,#text_large
	jp	xm_cancel

xm_end:
	ld	a,#ACK
	call	putc
	; The terminal program needs a moment to show text again.
	call	rx_quiet
	call	rx_quiet
	call	rx_quiet
	ld	a,#RAM_IMAGE
	call	show_image
	ret	c
	ld	a,#RAM_IMAGE
	call	check_header
	ld	b,a
	ld	a,(xm_page)
	cp	b
	ld	hl,#text_short
	jp	c,puts
	ld	a,#RAM_IMAGE
	call	verify
	ret	c
	ld	a,#1
	ld	(ram_valid),a
	ret

rx_block_byte:
	push	bc
	ld	b,#3
	call	rx_wait
	pop	bc
	ret

; ---- F: from RAM to flash ----------------------------------------------------------
; The block with the header is erased first and written last, and in it the
; 256 bytes that the header checks come last of all. Whatever stops this work,
; there is no valid header until every other byte of the image is there.

cmd_flash:
	ld	a,(ram_valid)
	or	a,a
	ld	hl,#text_load_first
	jp	z,puts
	ld	hl,#text_ram
	call	puts
	ld	a,#RAM_IMAGE
	call	verify
	ret	c
	call	flash_check
	ret	c
	ld	hl,#text_sure
	call	puts
	call	getc
	call	putc
	and	a,#0xDF
	cp	#0x59
	push	af
	call	newline
	pop	af
	ret	nz

; Write the checked image in RAM. Carry: the flash is not right.
flash_image:
	ld	a,#RAM_IMAGE
	call	check_header
	add	a,a
	ld	(fl_blocks),a
	xor	a,a
	ld	(fl_block),a
	ld	(fl_written),a
	call	erase_block
	jr	c,flash_failed
flash_next:
	ld	hl,#fl_block
	inc	(hl)
	ld	a,(fl_blocks)
	cp	(hl)
	jr	z,flash_header
	call	compare_block
	ld	a,#0x2E			; . for a block that is right already
	jr	z,flash_shown
	call	erase_block
	call	nc,write_block
	jr	c,flash_failed
	call	compare_block
	jr	nz,flash_failed
	ld	hl,#fl_written
	inc	(hl)
	ld	a,#0x23			; # for a new one
flash_shown:
	call	putc
	ld	a,(fl_block)
	and	a,#0x1F
	call	z,newline
	jr	flash_next
flash_header:
	ld	(hl),#0
	call	map_block
	inc	h
	inc	d
	ld	bc,#0x0F00
	call	write_bytes
	call	nc,map_block
	ld	bc,#0x0100
	call	nc,write_bytes
	jr	c,flash_failed
	call	compare_block
	jr	nz,flash_failed
	call	newline
	ld	a,(fl_written)
	inc	a
	call	put_decimal
	ld	hl,#text_written
	call	puts
	ld	hl,#text_flash
	call	puts
	ld	a,#FLASH_IMAGE
	jp	verify
flash_failed:
	ld	hl,#text_failed
	call	puts
	ld	a,(fl_block)
	call	put_decimal
	call	newline
	scf
	ret

; Is it the chip whose commands we know? Carry: no.
flash_check:
	call	flash_id
	ld	a,d
	cp	#0xBF
	jr	nz,flash_unknown
	ld	a,e
	cp	#0xB7
	ret	z
flash_unknown:
	ld	hl,#text_wrong_chip
	call	puts
	scf
	ret

; Map the 4 KiB block fl_block. HL = it in RAM, DE = it in flash. A, BC change.
map_block:
	ld	a,(fl_block)
	ld	e,a
	srl	a
	add	a,#FLASH_IMAGE		; never page 00h
	ld	bc,#DST_ENTRY
	out	(c),a
	add	a,#RAM_IMAGE - FLASH_IMAGE
	call	map_source
	ld	a,e
	and	a,#1
	rrca
	rrca
	rrca
	rrca				; 10h for the second half
	or	a,#>SRC
	ld	h,a
	xor	a,#>SRC ^ >DST
	ld	d,a
	ld	l,#0
	ld	e,l
	ret

; Zero flag: the block is the same in RAM and flash.
compare_block:
	call	map_block
	ld	b,#0x10			; 16 times 256
compare_byte:
	ld	a,(de)
	cp	(hl)
	ret	nz
	inc	e
	inc	l
	jp	nz,compare_byte
	inc	d
	inc	h
	djnz	compare_byte
	xor	a,a
	ret

; Carry: the chip did not do it.
erase_block:
	call	map_block
	call	flash_unlock
	ld	a,#0x80
	ld	(CMD1),a
	call	flash_unlock
	ld	a,#0x30
	ld	(de),a
	ld	a,#0xFF
	jr	flash_wait

; Write an erased block. Carry: the chip did not do it.
write_block:
	call	map_block
	ld	bc,#0x1000
; Write BC bytes from HL to DE.
write_bytes:
	ld	a,(hl)
	inc	a
	jr	z,write_skip		; erased already
	call	flash_unlock
	ld	a,#0xA0
	ld	(CMD1),a
	ld	a,(hl)
	ld	(de),a
	call	flash_wait
	ret	c
write_skip:
	inc	hl
	inc	de
	dec	bc
	ld	a,b
	or	a,c
	jr	nz,write_bytes
	ret

flash_unlock:
	ld	a,#0xAA
	ld	(CMD1),a
	ld	a,#0x55
	ld	(CMD2),a
	ret

; Wait until the byte at DE reads as A: a busy chip shows bit 7 inverted.
; Carry: not within 0.3 s.
flash_wait:
	push	hl
	push	bc
	ld	b,a
	ld	hl,#0
flash_poll:
	ld	a,(de)
	cp	b
	jr	z,flash_done
	dec	hl
	ld	a,h
	or	a,l
	jr	nz,flash_poll
	scf
flash_done:
	pop	bc
	pop	hl
	ret

; D = maker, E = chip: BFh, B7h for the SST39SF040.
flash_id:
	call	flash_unlock
	ld	a,#0x90
	ld	(CMD1),a
	ld	de,(CMD2 & 0xE000)
	ld	a,#0xF0
	ld	(CMD2),a
	ld	a,d
	ld	d,e
	ld	e,a
	ret

; ---- texts -----------------------------------------------------------------------

magic:
	.ascii	"KonaOS"
	.db	1			; the format of the header
MAGIC_SIZE	= . - magic

text_title:
	.db	CR, LF
	.asciz	"KonaOS loader 1.0.0\r\n"
text_konaos:
	.asciz	"KonaOS "
text_pages:
	.asciz	" pages\r\n"
text_none:
	.asciz	"no KonaOS\r\n"
text_update:
	.asciz	"Update from KonaOS\r\nRAM    "
text_escape:
	.asciz	"Escape for the monitor\r\n"
text_help:
	.ascii	"\r\n"
	.ascii	"I  what is installed\r\n"
	.ascii	"L  load an image from the PC into RAM\r\n"
	.ascii	"V  verify\r\n"
	.ascii	"F  write the image from RAM to flash\r\n"
	.ascii	"B  start KonaOS\r\n"
	.ascii	"X  start the image in RAM, the flash stays as it is\r\n"
	.asciz	"R  start again\r\n"
text_prompt:
	.asciz	"> "
text_chip:
	.asciz	"chip   "
text_flash:
	.asciz	"flash  "
text_ram:
	.asciz	"RAM    "
text_good:
	.asciz	"checksum good\r\n"
text_bad:
	.asciz	"checksum WRONG\r\n"
text_load_first:
	.asciz	"No image in RAM. Load one with L.\r\n"
text_send:
	.asciz	"Send konaos.img with XMODEM now. Escape stops.\r\n"
text_lost:
	.asciz	"\r\nThe connection was lost.\r\n"
text_stopped:
	.asciz	"\r\nStopped.\r\n"
text_large:
	.asciz	"\r\nThe file is too large.\r\n"
text_short:
	.asciz	"The file is not complete.\r\n"
text_wrong_chip:
	.asciz	"The flash chip is not an SST39SF040.\r\n"
text_sure:
	.asciz	"Replace KonaOS in flash? Y/N "
text_written:
	.asciz	" blocks written\r\n"
text_failed:
	.asciz	"\r\nFlash error in block "
