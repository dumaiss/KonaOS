; Shared opaque glyph emitter. Both the validated public text API
; and the fixed-grid terminal use this single implementation.
	.module gfx_emit
	.globl gfx_wait_ce
	.globl _gfx_draw_mode
	.globl _gfx_v9958_port_cmd
	.globl _gfx_v9958_port_data
	.globl _gfx_font6_page
	.globl _gfx_font4_page
	.globl _gfx_pair_page
	.area _DATA
; The emit's arguments (the atlas fills them too).
_gfx_e_x::
gfx_e_x::
	.ds 2
_gfx_e_y::
gfx_e_y::
	.ds 2
_gfx_e_ptr::
gfx_e_ptr::
	.ds 2
_gfx_e_n::
gfx_e_n::
	.ds 1
_gfx_e_fg::
gfx_e_fg::
	.ds 1
_gfx_e_bg::
gfx_e_bg::
	.ds 1
_gfx_e_font::
gfx_e_font::
	.ds 1

e_kind:
	.ds 1
e_col:
	.ds 1
e_rows:
	.ds 1
e_line:
	.ds 2
e_loop:
	.ds 2

; The expansion tables' key: built for this pair and kind.
pk_valid:
	.ds 1
pk_fg:
	.ds 1
pk_bg:
	.ds 1
pk_kind:
	.ds 1

	.area _CODE
; _gfx_opaque: the opaque glyphs gfx_e_ptr[0 .. gfx_e_n - 1] at
; (gfx_e_x, gfx_e_y) in gfx_e_fg on gfx_e_bg, font gfx_e_font.  The caller
; validated the geometry; the emit waits for the command engine, so the
; bytes land after every running command.  Clobbers everything but IX.
; ---------------------------------------------------------------------------
; Routine: _gfx_opaque
; Purpose:
;   Render validated opaque glyphs from shared emit state. Build
; colour expansion as needed, wait for engine, then stream each row
; through one of four address-taken emit loops. IX is preserved; main and
; alternate BC/DE/HL are scratch.
; Entry:
;   gfx_e_ptr/n/x/y/fg/bg/font describe fitted opaque glyphs and initialized
; workspace.
; Exit:
;   Shared state/register outputs are specified in Purpose; flags not
; promised there are scratch.
; Clobbers:
;   AF, BC, DE, HL. Alternate BC/DE/HL are scratch through emit; alternate
; AF is untouched by assembly instructions. EXX register-set selection is
; balanced.
; Stack:
;   Caller return frame and temporary pushed words on the same live stack;
; no SP switch.
; Interrupts:
;   No local DI/EI; preserve entry IFF unless a command-submission path
; below is reached. Caller serializes VDP latches and shared scratch.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
; Implementation walkthrough:
; 1. Skip zero glyph count and use the already installed RAM font.
; 2. Prepare expansion tables before streaming rows.
; 3. Program each row address and enter the selected computed emit loop.
; 4. Advance the alternate font row page before the next scanline.
_gfx_opaque::
	; Phase 1 — Skip zero glyph count and use the already installed RAM font.
	ld	a,(gfx_e_n)
	or	a
	ret	z
	call	gfx_wait_ce
	ld	a,(_gfx_draw_mode)
	or	a
	jr	z,gfx_emit_kind
	ld	a,#2
gfx_emit_kind:
	ld	hl,#gfx_e_font
	add	a,(hl)
	ld	(e_kind),a
	; Phase 2 — Prepare expansion tables before streaming rows.
	call	gfx_text_pairs
	; the column byte: x / 2 in GRAPHIC 6
	ld	hl,(gfx_e_x)
	ld	a,(_gfx_draw_mode)
	or	a
	jr	nz,gfx_emit_col
	srl	h
	rr	l
gfx_emit_col:
	ld	a,l
	ld	(e_col),a
	ld	hl,(gfx_e_y)
	ld	(e_line),hl
	; the inner loop of the kind
	ld	a,(e_kind)
	add	a,a
	ld	l,a
	ld	h,#0
	ld	de,#gfx_emit_loops
	add	hl,de
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	ld	(e_loop),de
	; the rows and the font's first row page
	ld	a,(gfx_e_font)
	or	a
	ld	a,(_gfx_font6_page)
	ld	b,#8
	jr	z,gfx_emit_font
	ld	a,(_gfx_font4_page)
	ld	b,#6
gfx_emit_font:
	ld	c,a
	ld	a,b
	ld	(e_rows),a
	ld	a,c
	exx
	ld	h,a			; H' = the font row page
	ld	a,(_gfx_pair_page)
	ld	d,a			; D' = the expansion page
	ld	a,(_gfx_v9958_port_data)
	ld	c,a			; C' = the data port
	exx
	; Phase 3 — Program each row address and enter the selected computed emit loop.
gfx_emit_row:
	; the scanline's VRAM address: R#14 = line >> 6, then A7-A0 (the
	; column) and A13-A8 (the line's low six bits) with the write bit
	ld	a,(_gfx_v9958_port_cmd)
	ld	c,a
	ld	hl,(e_line)
	ld	a,l
	rlca
	rlca
	and	#3
	bit	0,h
	jr	z,gfx_emit_r14
	or	#4
gfx_emit_r14:
	out	(c),a
	ld	a,#0x8E
	out	(c),a
	ld	a,(e_col)
	out	(c),a
	ld	a,l
	and	#0x3F
	or	#0x40
	out	(c),a
	; the glyphs
	ld	de,(gfx_e_ptr)
	ld	a,(gfx_e_n)
	ld	b,a
	ld	hl,(e_loop)
	call	gfx_jp_hl
	exx
	; Phase 4 — Advance the alternate font row page before the next scanline.
	inc	h			; the next row page
	exx
	ld	hl,(e_line)
	inc	hl
	ld	(e_line),hl
	ld	hl,#e_rows
	dec	(hl)
	jr	nz,gfx_emit_row
	ret

; Routine: gfx_jp_hl
; Purpose:
;   Computed tail entry to the emit loop in HL; it adds no return frame. The
; selected loop RET consumes the CALL to this trampoline.
; Entry:
;   HL=address-taken emit-loop entry with its prepared main/alternate
; registers.
; Exit:
;   Computed JP transfers directly; selected emit RET returns to trampoline
; caller.
; Clobbers:
;   No register or flag changed by JP itself. Alternate registers are
; untouched by this assembly path. IX/IY have no local assignments; any C
; callee follows its compiler ABI.
; Stack:
;   No extra return frame beyond the CALL to this trampoline.
; Interrupts:
;   IFF unchanged by JP; target loop owns its local effects.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
gfx_jp_hl:
	jp	(hl)

gfx_emit_loops:
	.dw	gfx_emit_k0
	.dw	gfx_emit_k1
	.dw	gfx_emit_k2
	.dw	gfx_emit_k3

; kind 0, GRAPHIC 6 6x8: three bytes per glyph row.
; Routine: gfx_emit_k0
; Purpose:
;   Emit one G6 6x8 row: main DE points to byte glyph codes and B counts
; glyphs; alternate registers address font/expansion pages and data port.
; Three packed bytes per glyph; return to emit caller with register set
; selection balanced.
; Entry:
;   Main DE=glyph bytes,B=count; alternate HL/font row and DE/pair table,
; C=data port.
; Exit:
;   Shared state/register outputs are specified in Purpose; flags not
; promised there are scratch.
; Clobbers:
;   AF, BC, DE, HL. Alternate BC/DE/HL are scratch through emit; alternate
; AF is untouched by assembly instructions. EXX register-set selection is
; balanced.
; Stack:
;   Caller return frame and temporary pushed words on the same live stack;
; no SP switch.
; Interrupts:
;   No local DI/EI; preserve entry IFF unless a command-submission path
; below is reached. Caller serializes VDP latches and shared scratch.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
gfx_emit_k0:
	ld	a,(de)
	inc	de
	exx
	ld	l,a
	ld	e,(hl)
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	exx
	djnz	gfx_emit_k0
	ret

; kind 1, GRAPHIC 6 4x6: two bytes per glyph row.
; Routine: gfx_emit_k1
; Purpose:
;   Emit one G6 4x6 row using main DE/B and alternate font/pair registers.
; Two packed bytes per glyph; EXX selection is balanced at RET.
; Entry:
;   Main DE=glyph bytes,B=count; alternate row/pair pages and C=data port.
; Exit:
;   Shared state/register outputs are specified in Purpose; flags not
; promised there are scratch.
; Clobbers:
;   AF, BC, DE, HL. Alternate BC/DE/HL are scratch through emit; alternate
; AF is untouched by assembly instructions. EXX register-set selection is
; balanced.
; Stack:
;   Caller return frame and temporary pushed words on the same live stack;
; no SP switch.
; Interrupts:
;   No local DI/EI; preserve entry IFF unless a command-submission path
; below is reached. Caller serializes VDP latches and shared scratch.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
gfx_emit_k1:
	ld	a,(de)
	inc	de
	exx
	ld	l,a
	ld	e,(hl)
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	exx
	djnz	gfx_emit_k1
	ret

; kind 2, GRAPHIC 7 6x8: six bytes per glyph row, four from page A and
; two from page B.
; Routine: gfx_emit_k2
; Purpose:
;   Emit one G7 6x8 row using two expansion pages, four then two bytes per
; glyph. Main DE/B and alternate BC/DE/HL are live scratch; EXX selection is
; balanced at RET.
; Entry:
;   Main DE=glyph bytes,B=count; alternate font/two expansion pages and
; C=data port.
; Exit:
;   Shared state/register outputs are specified in Purpose; flags not
; promised there are scratch.
; Clobbers:
;   AF, BC, DE, HL. Alternate BC/DE/HL are scratch through emit; alternate
; AF is untouched by assembly instructions. EXX register-set selection is
; balanced.
; Stack:
;   Caller return frame and temporary pushed words on the same live stack;
; no SP switch.
; Interrupts:
;   No local DI/EI; preserve entry IFF unless a command-submission path
; below is reached. Caller serializes VDP latches and shared scratch.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
gfx_emit_k2:
	ld	a,(de)
	inc	de
	exx
	ld	l,a
	ld	e,(hl)
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	inc	d
	ld	e,(hl)
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	dec	d
	exx
	djnz	gfx_emit_k2
	ret

; kind 3, GRAPHIC 7 4x6: four bytes per glyph row (the font byte is the
; pixels * 2; the table's entries are four bytes).
; Routine: gfx_emit_k3
; Purpose:
;   Emit one G7 4x6 row, four expanded bytes per glyph. Main DE/B and
; alternate BC/DE/HL are live scratch; EXX selection is balanced at RET.
; Entry:
;   Main DE=glyph bytes,B=count; alternate font/expansion pages and C=data
; port.
; Exit:
;   Shared state/register outputs are specified in Purpose; flags not
; promised there are scratch.
; Clobbers:
;   AF, BC, DE, HL. Alternate BC/DE/HL are scratch through emit; alternate
; AF is untouched by assembly instructions. EXX register-set selection is
; balanced.
; Stack:
;   Caller return frame and temporary pushed words on the same live stack;
; no SP switch.
; Interrupts:
;   No local DI/EI; preserve entry IFF unless a command-submission path
; below is reached. Caller serializes VDP latches and shared scratch.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
gfx_emit_k3:
	ld	a,(de)
	inc	de
	exx
	ld	l,a
	ld	a,(hl)
	add	a,a
	ld	e,a
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	inc	e
	ld	a,(de)
	out	(c),a
	exx
	djnz	gfx_emit_k3
	ret

; ---------------------------------------------------------------------------
; gfx_text_pairs: the expansion tables for (gfx_e_fg, gfx_e_bg, e_kind),
; rebuilt only when the key changes.
; ---------------------------------------------------------------------------
; Routine: gfx_text_pairs
; Purpose:
;   Reuse expansion tables only when valid colour/font-kind key matches;
; otherwise publish key and rebuild mode-specific packed-byte tables. Caller
; serializes shared page use and supplies initialized page bases.
; Entry:
;   gfx_e_fg/bg/e_kind key and initialized gfx_pair_page workspace.
; Exit:
;   Shared state/register outputs are specified in Purpose; flags not
; promised there are scratch.
; Clobbers:
;   AF, BC, DE, HL. Alternate registers are untouched by this assembly path.
; IX/IY have no local assignments; any C callee follows its compiler ABI.
; Stack:
;   Caller return frame and temporary pushed words on the same live stack;
; no SP switch.
; Interrupts:
;   No local DI/EI; preserve entry IFF unless a command-submission path
; below is reached. Caller serializes VDP latches and shared scratch.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
; Implementation walkthrough:
; 1. Compare cached colour/font-kind key before reusing expansions.
; 2. Publish the replacement key and select its packed representation.
; 3. Build the two-page 6x8 G7 representation after other mode cases.
gfx_text_pairs:
	; Phase 1 — Compare cached colour/font-kind key before reusing expansions.
	ld	a,(pk_valid)
	or	a
	jr	z,gfx_pairs_build
	ld	a,(e_kind)
	ld	hl,#pk_kind
	cp	(hl)
	jr	nz,gfx_pairs_build
	ld	a,(gfx_e_fg)
	ld	hl,#pk_fg
	cp	(hl)
	jr	nz,gfx_pairs_build
	ld	a,(gfx_e_bg)
	ld	hl,#pk_bg
	cp	(hl)
	ret	z
	; Phase 2 — Publish the replacement key and select its packed representation.
gfx_pairs_build:
	ld	a,#1
	ld	(pk_valid),a
	ld	a,(e_kind)
	ld	(pk_kind),a
	ld	a,(gfx_e_fg)
	ld	(pk_fg),a
	ld	a,(gfx_e_bg)
	ld	(pk_bg),a
	ld	a,(e_kind)
	cp	#2
	jr	nc,gfx_pairs_g7_kinds
	; GRAPHIC 6: the four two-pixel bytes (00 bg|bg, 01 bg|fg, 10 fg|bg,
	; 11 fg|fg) at page B's start, so a pattern indexes them with L
	ld	a,(_gfx_pair_page)
	ld	h,a
	inc	h
	ld	l,#0
	ld	a,(gfx_e_bg)
	ld	e,a
	ld	a,(gfx_e_fg)
	ld	d,a
	ld	a,e
	add	a,a
	add	a,a
	add	a,a
	add	a,a
	ld	c,a			; bg << 4
	or	e
	ld	(hl),a
	inc	l
	ld	a,c
	or	d
	ld	(hl),a
	inc	l
	ld	a,d
	add	a,a
	add	a,a
	add	a,a
	add	a,a
	ld	c,a			; fg << 4
	or	e
	ld	(hl),a
	inc	l
	ld	a,c
	or	d
	ld	(hl),a
	; DE = page A, the table; H = page B, L = a pattern
	ld	a,(_gfx_pair_page)
	ld	d,a
	ld	e,#0
	ld	a,(e_kind)
	or	a
	jr	z,gfx_pairs_k0
	; kind 1: 16 entries of two bytes, [p(i >> 2), p(i & 3)]
	ld	c,#0
gfx_pairs_k1_loop:
	ld	a,c
	rrca
	rrca
	and	#3
	ld	l,a
	ld	a,(hl)
	ld	(de),a
	inc	e
	ld	a,c
	and	#3
	ld	l,a
	ld	a,(hl)
	ld	(de),a
	inc	e
	inc	c
	ld	a,c
	cp	#16
	jr	nz,gfx_pairs_k1_loop
	ret
gfx_pairs_k0:
	; Each group covers four consecutive six-bit patterns. E is the
	; four-byte entry offset, so bits 7:6 and 5:4 select the first two
	; pairs for the whole group. L counts the four possible last pairs.
gfx_pairs_k0_group:
	ld	a,e
	rlca
	rlca
	and	#3
	ld	l,a
	ld	b,(hl)
	ld	a,e
	rrca
	rrca
	rrca
	rrca
	and	#3
	ld	l,a
	ld	c,(hl)
	ld	l,#0
gfx_pairs_k0_loop:
	ld	a,b
	ld	(de),a
	inc	e
	ld	a,c
	ld	(de),a
	inc	e
	ld	a,(hl)
	ld	(de),a
	inc	e
	inc	e			; leave the fourth byte untouched
	inc	l
	bit	2,l
	jr	z,gfx_pairs_k0_loop
	ld	a,e			; wrap after 16 groups, still in page A
	or	a
	jr	nz,gfx_pairs_k0_group
	ret

gfx_pairs_g7_kinds:
	ld	a,(gfx_e_fg)
	ld	d,a			; D = fg
	ld	a,(gfx_e_bg)
	ld	e,a			; E = bg
	ld	a,(_gfx_pair_page)
	ld	h,a
	ld	l,#0
	ld	a,(e_kind)
	cp	#2
	jr	z,gfx_pairs_k2
	; kind 3: 16 entries of four pixel bytes (bits 3..0)
	ld	c,#0
gfx_pairs_k3_loop:
	ld	a,c
	add	a,a
	add	a,a
	add	a,a
	add	a,a			; the index in bits 7..4
	call	gfx_pairs_g7_4
	inc	c
	ld	a,c
	cp	#16
	jr	nz,gfx_pairs_k3_loop
	ret
	; Phase 3 — Build the two-page 6x8 G7 representation after other mode cases.
gfx_pairs_k2:
	; kind 2: 64 entries; pixels 0-3 (bits 5..2) on page A, 4-5 on page B
	ld	c,#0
gfx_pairs_k2_loop:
	ld	a,c
	add	a,a
	add	a,a			; the index in bits 7..2
	call	gfx_pairs_g7_4
	inc	h
	dec	l
	dec	l
	dec	l
	dec	l
	ld	a,c
	rrca
	rrca				; bits 1..0 to 7..6
	call	gfx_pairs_g7_2
	inc	l
	inc	l
	dec	h
	inc	c
	ld	a,c
	cp	#64
	jr	nz,gfx_pairs_k2_loop
	ret

; Four (gfx_pairs_g7_4) or two (gfx_pairs_g7_2) pixel bytes from A's top
; bits at (HL++): D for a set bit, E otherwise.  Keeps BC, DE.
; Routine: gfx_pairs_g7_4
; Purpose:
;   Write four palette bytes selected by A high bits, D foreground/E
; background, by calling then falling through the two-pixel helper. BC/DE
; are preserved locally; HL advances four.
; Entry:
;   A=source high pixel bits,HL=destination,D=foreground,E=background.
; Exit:
;   Two/four bytes filled and HL advanced; BC/DE/IX/IY and alternate
; registers untouched.
; Clobbers:
;   AF, HL. Alternate registers are untouched by this assembly path. IX/IY
; have no local assignments; any C callee follows its compiler ABI.
; Stack:
;   Four-byte helper CALLs two-byte helper then falls through its body;
; original return retained.
; Interrupts:
;   IFF unchanged; no DI/EI.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
gfx_pairs_g7_4:
	call	gfx_pairs_g7_2
; Routine: gfx_pairs_g7_2
; Purpose:
;   Write two palette bytes selected by A high bits, D foreground/E
; background. BC/DE are preserved locally; AF/HL change.
; Entry:
;   A=source high pixel bits,HL=destination,D=foreground,E=background.
; Exit:
;   Two/four bytes filled and HL advanced; BC/DE/IX/IY and alternate
; registers untouched.
; Clobbers:
;   AF, HL. Alternate registers are untouched by this assembly path. IX/IY
; have no local assignments; any C callee follows its compiler ABI.
; Stack:
;   Four-byte helper CALLs two-byte helper then falls through its body;
; original return retained.
; Interrupts:
;   IFF unchanged; no DI/EI.
; Mapping:
;   Live code, shared data, arguments and stack remain mapped across every
; direct access; no DAT mapping transition occurs in these assembly bodies.
gfx_pairs_g7_2:
	ld	(hl),e
	add	a,a
	jr	nc,gfx_pairs_g7_bit1
	ld	(hl),d
gfx_pairs_g7_bit1:
	inc	l
	ld	(hl),e
	add	a,a
	jr	nc,gfx_pairs_g7_bit2
	ld	(hl),d
gfx_pairs_g7_bit2:
	inc	l
	ret
