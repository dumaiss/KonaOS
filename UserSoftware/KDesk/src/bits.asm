; Lines of text between video memory and memory, with one bit for each pixel:
; 1 for the ink, colour 3, and 0 for the paper, colour 5. The display must not
; be in use by a command or another program. Hardware WAIT paces the ports.
;
; void bits_read(uint8_t line, uint8_t *to);          A = line, DE = 64 bytes
; void bits_write(uint8_t line, const uint8_t *from); the same
; void bits_cells(uint8_t line, uint8_t *to);         the same, 85 bytes with
;	six pixels each in bits 7 to 2, as in the letter pages of libgfx
; uint8_t bits_find(const uint8_t *cell, const uint8_t *pages); HL = its eight
;	lines, DE = the first of the letter pages. The code, or a blank

	.module bits

	.globl _bits_read
	.globl _bits_write
	.globl _bits_cells
	.globl _bits_find
	.globl _gfx_v9958_port_cmd
	.globl _gfx_v9958_port_data

PAPERS	= 0x55
INKS	= 0x33

	.area _CODE

; Go to the start of line A, B = 0 to read or 40h to write. Return HL = DE and
; C = data port. DE is lost.
address:
	ld	l,a
	ld	a,(_gfx_v9958_port_cmd)
	ld	c,a
	ld	a,l
	rlca
	rlca
	and	a,#3
	out	(c),a
	ld	a,#0x8e			; R#14
	out	(c),a
	xor	a,a
	out	(c),a
	ld	a,l
	and	a,#0x3f
	or	a,b
	out	(c),a
	ld	a,(_gfx_v9958_port_data)
	ld	c,a
	ex	de,hl
	ret

; Bit 1 of each pixel tells the colours apart.
_bits_read::
	ld	b,#0
	call	address
	ld	b,#64
1$:	ld	e,#1			; it leaves E after eight pixels
2$:	in	a,(c)
	add	a,a
	add	a,a
	add	a,a
	rl	e
	add	a,a
	add	a,a
	add	a,a
	add	a,a
	rl	e
	jr	nc,2$
	ld	(hl),e
	inc	hl
	djnz	1$
	ret

_bits_write::
	ld	b,#0x40
	call	address
	ld	b,#64
1$:	ld	d,(hl)
	inc	hl
	ld	e,#4
2$:	ld	a,#PAPERS
	rl	d
	jr	nc,3$
	xor	a,#(PAPERS^INKS)&0xf0
3$:	rl	d
	jr	nc,4$
	xor	a,#(PAPERS^INKS)&0x0f
4$:	out	(c),a
	dec	e
	jr	nz,2$
	djnz	1$
	ret

_bits_cells::
	ld	b,#0
	call	address
	ld	b,#85
1$:	ld	e,#4			; it leaves E after six pixels
2$:	in	a,(c)
	add	a,a
	add	a,a
	add	a,a
	rl	e
	add	a,a
	add	a,a
	add	a,a
	add	a,a
	rl	e
	jr	nc,2$
	sla	e
	sla	e
	ld	(hl),e
	inc	hl
	djnz	1$
	ret

; Search line 4 of the letters from the code after the blank to 255, then from
; 0. Compare all lines where it is the same.
_bits_find::
	ex	de,hl			; DE = cell
	push	hl
	ld	hl,#4
	add	hl,de
	ld	a,(hl)
	pop	hl
	inc	h
	inc	h
	inc	h
	inc	h
	ld	l,#33
	ld	bc,#223
next:	cpir
	jr	nz,none
	push	hl
	push	de
	push	af
	push	bc
	dec	hl			; the place that was equal
	ld	a,h
	sub	a,#4
	ld	h,a
	ld	b,#8
1$:	ld	a,(de)
	cp	a,(hl)
	jr	nz,2$
	inc	de
	inc	h
	djnz	1$
	ld	a,l			; the code
	pop	bc
	pop	bc
	pop	de
	pop	hl
	ret
2$:	pop	bc
	pop	af
	pop	de
	pop	hl
	inc	c			; at most 223 are left
	dec	c
	jr	nz,next
none:	inc	l			; L = 0 after the first part, then 32
	dec	l
	ld	a,#32
	ret	nz
	dec	h
	push	hl
	ld	hl,#4
	add	hl,de
	ld	a,(hl)
	pop	hl
	ld	bc,#32
	jr	next
