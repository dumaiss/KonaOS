; -----------------------------------------------------------------------------
; V9958 video port I/O and streaming primitives (drivers/v9958, MOD module).
;
; Every A0h-A4h access for the VIDEO class lives here; v9958.c owns the
; sequencing, register values, palette table, atlas conversion and the
; class operation validation.  The timing-critical pieces are in this
; file so the proven behavior does not depend on compiler output:
;
;   - the bounded bootstrap delay (software pacing while R#25.WTE=0);
;   - the paced register write (value, delay, register|80h, delay);
;   - the native-WAIT register write (value, register|80h);
;   - the CE completion wait and the frame interrupt's acknowledge;
;   - the four port streams (control/data/palette/indirect) used for
;     operations, VRAM addressing bytes, atlas rows and command blocks;
; Call convention (sdcccall(0), the default of this project's SDCC):
;   void   f(uint8_t value)              A = value
;   void   f(uint8_t value, uint8_t reg) A = value, L = reg
;   void   f(struct v9958_block *b)      HL = block
;   uint8_t f(void)                      A = L = result
;
; struct v9958_block layout (driver-private):
;   src    0..1  const uint8_t *source
;   length 2..3  uint16_t byte count (1..65535)
; The streams deliberately accept any 16-bit length: the historical
; 16-byte non-block ceiling belongs to the old Virtual Drip transport
; contract, not to this directly attached chip.
; -----------------------------------------------------------------------------

	.module v9958_io
	.include "hardware.inc"

	.globl _v9958_io_bootstrap_delay
	.globl _v9958_io_reg_paced
	.globl _v9958_io_reg
	.globl _v9958_io_wait_command
	.globl _v9958_io_latch_write
	.globl _v9958_io_stream_ctrl
	.globl _v9958_io_stream_data
	.globl _v9958_io_stream_palette
	.globl _v9958_io_stream_indirect
	.globl _v9958_status0
	.globl _v9958_io_select_status0
	.globl _v9958_io_vblank_ack
	.area _DRIVER_UI

; ----------------------------------------------------------------------
; Routine: _v9958_io_bootstrap_delay
;
; Purpose:
;   Register-only bounded bootstrap pacing.
; Entry:
;   Current mapped driver CALL frame.
; Exit:
;   Delay loop completes; all main/alternate registers and flags
;   preserved.
; Clobbers:
;   None; BC saved/restored, DJNZ does not alter flags.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; caller serializes state and hardware ownership.
;
;
; Algorithm details:
;   void v9958_io_bootstrap_delay(void);
;     Bounded software pacing for accesses made while R#25.WTE=0, exactly
;     the proven count: the loop is register-only, preserves every caller
;     register, and never relies on incidental instruction timing.
;
; ----------------------------------------------------------------------
_v9958_io_bootstrap_delay::
	push	bc
	ld	b,#KOS_V9958_BOOT_DELAY_COUNT
v9958_delay_loop:
	djnz	v9958_delay_loop
	pop	bc
	ret

; ----------------------------------------------------------------------
; Routine: _v9958_io_reg_paced
;
; Purpose:
;   Write bootstrap register pair with software spacing.
; Entry:
;   A=value,L=register; porch bypassed/WTE0, caller serializes latch and
;   IRQ status reads.
; Exit:
;   Value then register|80h output with pacing; no acknowledgment.
; Clobbers:
;   AF; L/main pairs otherwise retained, alternate sets untouched.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI, caller protects pair if asynchronous status reads
;   possible.
;
;
; Algorithm details:
;   void v9958_io_reg_paced(uint8_t value, uint8_t reg);  A=value, L=reg
;     Bootstrap register write: value, paced, register | 80h, paced.  Only
;     valid while the porch is bypassed and WTE=0.
;
; ----------------------------------------------------------------------
_v9958_io_reg_paced::
	out	(KOS_V9958_CMD_PORT),a
	call	_v9958_io_bootstrap_delay
	ld	a,l
	or	#KOS_V9958_REG_SELECT
	out	(KOS_V9958_CMD_PORT),a
	jp	_v9958_io_bootstrap_delay

; ---------------------------------------------------------------------------
; The vertical-blank event (v9958_proto.c).  While a program holds the
; VDP with the frame interrupt subscribed, status register 0 is selected
; (`v9958_status0` = 1): the interrupt is released by reading it, and it is
; the status a TMS9918-style program reads.  Reading status also resets the
; command port's two-byte latch, so while the flag is set this driver's
; register writes are masked, and its command-engine polls select status
; register 2 around the poll (`v9958_poll_s2`), which the acknowledge
; honours.
; ---------------------------------------------------------------------------
	.area _DRIVER_STATE
_v9958_status0::
	.ds	1
v9958_poll_s2:
	.ds	1

	.area _DRIVER_UI

; ----------------------------------------------------------------------
; Routine: v9958_irq_off
; Purpose:
;   Capture IFF2 and mask IRQs for VDP latch/status sequence.
; Entry:
;   Mapped driver stack/code, no arguments.
; Exit:
;   A1 enabled sample,0 disabled sample; IRQs masked.
; Preserves:
;   BC, DE, HL, IX, IY; alternate sets untouched.
; Clobbers:
;   A and flags.
; Stack:
;   Normal CALL/RET, no switch.
; Mapping:
;   No DAT changes.
; Interrupts:
;   Up to three LD A,I samples before DI; caller restores via
;   v9958_irq_on.
;
; Implementation walkthrough:
;   1. Sample IFF2 retries before masking; flags carry sample.
;   2. Return enabled token only for observed enabled branch, with IRQs
;   masked.
; ----------------------------------------------------------------------
	; Phase 1 — Sample IFF2 retries before masking; flags carry sample.
v9958_irq_off:
	ld	a,i
	jp	pe,v9958_irq_was_on
	ld	a,i
	jp	pe,v9958_irq_was_on
	ld	a,i
	jp	pe,v9958_irq_was_on
	di
	xor	a
	ret
	; Phase 2 — Return enabled token only for observed enabled branch, with
	; IRQs masked.
v9958_irq_was_on:
	di
	ld	a,#1
	ret

; ----------------------------------------------------------------------
; Routine: v9958_irq_on
; Purpose:
;   Restore previously captured IRQ-enable token after a masked region.
; Entry:
;   A=token and IRQs already masked by matching save helper.
; Exit:
;   Token 0 returns with caller-established DI; nonzero enables with
;   EI/RET. No value result.
; Preserves:
;   A and main pairs; alternate registers untouched.
; Clobbers:
;   Flags from OR A.
; Stack:
;   Normal CALL/RET or tail-return, no switch.
; Mapping:
;   No DAT operation.
; Interrupts:
;   Zero does not execute DI; entry precondition supplies masked state. EI
;   delay covers RET on nonzero branch.
;
; Implementation walkthrough:
;   1. Test caller token before selecting unchanged/masked/enabled return.
;   2. Complete return with EI delay where selected; token restoration
;   owns no DAT state.
; ----------------------------------------------------------------------
	; Phase 1 — Test caller token before selecting unchanged/masked/enabled
	; return.
v9958_irq_on:
	or	a
	; Phase 2 — Complete return with EI delay where selected; token
	; restoration owns no DAT state.
	ret	z
	ei
	ret

; ----------------------------------------------------------------------
; Routine: v9958_select_status
;
; Purpose:
;   Write VDP R15 selector as two-byte pair.
; Entry:
;   A=status index; caller serializes/masks when atomic pair required.
; Exit:
;   R15 updated, A=R15-select byte, no value status.
; Clobbers:
;   A; other main/alternate registers and flags retained locally.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; caller owns latch atomicity.
;
;
; Algorithm details:
;   R#15 = A, as one two-byte pair (the caller masks while it matters).
;
; ----------------------------------------------------------------------
v9958_select_status:
	out	(KOS_V9958_CMD_PORT),a
	ld	a,#(KOS_V9958_REG_R15 | KOS_V9958_REG_SELECT)
	out	(KOS_V9958_CMD_PORT),a
	ret

; ----------------------------------------------------------------------
; Routine: _v9958_io_select_status0
;
; Purpose:
;   Select VDP status 0 and publish acknowledgment mode.
; Entry:
;   Serialized VDP ownership, valid driver stack/state.
; Exit:
;   Hardware status selector 0 and status 0 flag 1; no result.
; Clobbers:
;   AF; main pairs and alternate sets untouched locally.
; Stack:
;   Current mapped stack, one saved AF plus helper frames; no switch.
; Mapping:
;   No DAT write, driver state remains visible.
; Interrupts:
;   Capture entry IFF/DI before two-byte selector write; publish flag
;   before restoring token.
;
; Implementation walkthrough:
;   1. Capture/mask before selector and state publication.
;   2. Restore entry IFF only after selector 0 flag is valid.
; ----------------------------------------------------------------------
_v9958_io_select_status0::
	; Phase 1 — Capture/mask before selector and state publication.
	call	v9958_irq_off
	push	af
	xor	a
	call	v9958_select_status
	ld	a,#1
	ld	(_v9958_status0),a
	; Phase 2 — Restore entry IFF only after selector 0 flag is valid.
	pop	af
	jp	v9958_irq_on

; ----------------------------------------------------------------------
; Routine: _v9958_io_vblank_ack
;
; Purpose:
;   Acknowledge VDP frame flag while preserving foreground selector.
; Entry:
;   IRQ context/masked, status 0 mode and poll flag initialized.
; Exit:
;   Frame flag cleared; when foreground polls 2 temporarily select 0 then
;   restore 2. No return value.
; Clobbers:
;   A/flags; all other main/alternate registers untouched locally.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; entry is masked IRQ context. Retain executive mask
;   throughout selector acknowledgment and return.
;
;
; Algorithm details:
;   void v9958_io_vblank_ack(void);
;     The frame interrupt's acknowledge (interrupt context, masked): read
;     status register 0, which clears the frame flag and releases /INT.  A
;     command-engine poll may have status register 2 selected: then status
;     register 0 is selected for the read and 2 again after it.
;
;
; Implementation walkthrough:
;   1. Inspect foreground poll state under IRQ mask.
;   2. Temporarily select0 to acknowledge, restore2 so foreground CE poll remains valid.
; ----------------------------------------------------------------------
_v9958_io_vblank_ack::
	; Phase 1 — Inspect foreground poll state under IRQ mask.
	ld	a,(v9958_poll_s2)
	or	a
	jr	nz,v9958_ack_in_poll
	in	a,(KOS_V9958_CMD_PORT)
	ret
	; Phase 2 — Temporarily select 0 to acknowledge, restore 2 so foreground
	; CE
	; poll remains valid.
v9958_ack_in_poll:
	xor	a
	call	v9958_select_status
	in	a,(KOS_V9958_CMD_PORT)
	ld	a,#KOS_V9958_R15_STATUS2
	jp	v9958_select_status

; ----------------------------------------------------------------------
; Routine: _v9958_io_reg
;
; Purpose:
;   Write a native-WAIT VDP register pair.
; Entry:
;   A=value,L=register, WTE1/porch enabled and serialized VDP latch.
; Exit:
;   Two command-port writes; no hardware acknowledgment or result.
; Clobbers:
;   AF,H,E; BC,D,IX,IY untouched locally, L retained.
; Stack:
;   Current driver/renderer stack; helper CALLs but no switch.
; Mapping:
;   Domain code/state remain visible, no DAT write.
; Interrupts:
;   status 0 clear uses unmasked pair; status 0 set captures IFF/DI through
;   pair then restores token. Caller prevents other direct port writers.
;
; Implementation walkthrough:
;   1. Preserve value before choosing ordinary or status0-protected pair.
;   2. Capture IFF/DI before paired latch write, restore only after second byte.
; ----------------------------------------------------------------------
_v9958_io_reg::
	; Phase 1 — Preserve value before choosing ordinary or status 0-protected
	; pair.
	ld	h,a
	ld	a,(_v9958_status0)
	or	a
	jr	nz,v9958_reg_masked
	ld	a,h
	out	(KOS_V9958_CMD_PORT),a
	ld	a,l
	or	#KOS_V9958_REG_SELECT
	out	(KOS_V9958_CMD_PORT),a
	ret
	; Phase 2 — Capture IFF/DI before paired latch write, restore only after
	; second byte.
v9958_reg_masked:
	call	v9958_irq_off
	ld	e,a
	ld	a,h
	out	(KOS_V9958_CMD_PORT),a
	ld	a,l
	or	#KOS_V9958_REG_SELECT
	out	(KOS_V9958_CMD_PORT),a
	ld	a,e
	jp	v9958_irq_on

; ----------------------------------------------------------------------
; Routine: _v9958_io_wait_command
;
; Purpose:
;   Wait for VDP command-engine CE clear.
; Entry:
;   Foreground, serialized VDP access and status selector tracking; never
;   ISR.
; Exit:
;   CE clear, original status 0 mode retained. No timeout or failure
;   result; faulty hardware can block.
; Clobbers:
;   AF; main pairs/alternate sets untouched locally.
; Stack:
;   Current driver/renderer stack, saved AF and helper CALLs; no switch.
; Mapping:
;   No DAT write; state/code remain mapped.
; Interrupts:
;   Ordinary status 2 polls do not mask. In status 0 mode capture IFF/DI to
;   select 2 and publish poll flag, restore while polling, then capture/DI
;   again to clear flag/select 0 before restoring. IRQ acknowledgment
;   honors poll flag.
;
; Implementation walkthrough:
;   1. Choose ordinary status 2 polling or coordinated status 0 handoff.
;   2. Under captured DI select 2/publish poll flag, then restore for wait.
;   3. After CE clears, capture/DI again and restore status 0/flag before IFF.
; ----------------------------------------------------------------------
_v9958_io_wait_command::
	; Phase 1 — Choose ordinary status 2 polling or coordinated status 0
	; handoff.
	ld	a,(_v9958_status0)
	or	a
	jr	nz,v9958_wait_cmd_s0
v9958_wait_cmd_loop:
	in	a,(KOS_V9958_CMD_PORT)
	and	#KOS_V9958_STATUS2_CE
	jr	nz,v9958_wait_cmd_loop
	ret
	; Status register 0 is the frame interrupt's: select 2 for the poll,
	; tell the acknowledge, and select 0 again after it.
	; Phase 2 — Under captured DI select 2/publish poll flag, then restore for
	; wait.
v9958_wait_cmd_s0:
	call	v9958_irq_off
	push	af
	ld	a,#KOS_V9958_R15_STATUS2
	call	v9958_select_status
	ld	a,#1
	ld	(v9958_poll_s2),a
	pop	af
	call	v9958_irq_on
	; Phase 3 — After CE clears, capture/DI again and restore status 0/flag
	; before IFF.
v9958_wait_cmd_s2:
	in	a,(KOS_V9958_CMD_PORT)
	and	#KOS_V9958_STATUS2_CE
	jr	nz,v9958_wait_cmd_s2
	call	v9958_irq_off
	push	af
	xor	a
	ld	(v9958_poll_s2),a
	call	v9958_select_status
	pop	af
	jp	v9958_irq_on

; ----------------------------------------------------------------------
; Routine: _v9958_io_latch_write
;
; Purpose:
;   Output configuration latch shadow value.
; Entry:
;   A=value prepared by C shadow owner preserving interrupt-route bit.
; Exit:
;   One latch write, no result.
; Clobbers:
;   No register/flag changes locally.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; caller serializes state and hardware ownership.
;
;
; Algorithm details:
;   void v9958_io_latch_write(uint8_t value);  A=value
;     LunchCrema configuration latch.  The C caller owns the shadow and
;     preserves D0 (interrupt route) on every write; this primitive only
;     emits the byte.
;
; ----------------------------------------------------------------------
_v9958_io_latch_write::
	out	(KOS_V9958_CONFIG_PORT),a
	ret

; ---------------------------------------------------------------------------
; Streaming primitives.  Each one loads {src, length} from the block in
; HL, then writes every byte to its port.  A zero length is accepted by
; the primitive (no bytes); the C class dispatcher validates non-zero
; length before any I/O.
; ---------------------------------------------------------------------------

; ----------------------------------------------------------------------
; Routine: v9958_load_block
;
; Purpose:
;   Load borrowed stream descriptor.
; Entry:
;   HL points to readable {src:u16,length:u16}; no bounds validation.
; Exit:
;   HL=src,BC=length,Z when length 0.
; Clobbers:
;   AF,BC,DE,HL; IX/IY/alternate sets untouched locally.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; caller serializes state and hardware ownership.
;
;
; Algorithm details:
;   Load the block in HL; return HL=src, BC=length, Z set when length==0.
;
; ----------------------------------------------------------------------
v9958_load_block:
	ld	e,(hl)
	inc	hl
	ld	d,(hl)
	inc	hl
	ld	c,(hl)
	inc	hl
	ld	b,(hl)
	ex	de,hl
	ld	a,b
	or	c
	ret

; ----------------------------------------------------------------------
; Routine: _v9958_io_stream_ctrl
;
; Purpose:
;   Stream complete block to VDP command/control port.
; Entry:
;   HL=readable block with borrowed readable src and 16-bit length; caller
;   owns VDP setup/serialization.
; Exit:
;   Zero length no output, otherwise every byte output in order; no
;   timeout/error result.
; Clobbers:
;   AF,BC,DE,HL; IX/IY/alternate sets untouched locally.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; caller prevents asynchronous latch/status interference
;   where required.
;
;
; Algorithm details:
;   void v9958_io_stream_ctrl(struct v9958_block *block);
;
; ----------------------------------------------------------------------
_v9958_io_stream_ctrl::
	call	v9958_load_block
	ret	z
v9958_ctrl_loop:
	ld	a,(hl)
	out	(KOS_V9958_CMD_PORT),a
	inc	hl
	dec	bc
	ld	a,b
	or	c
	jr	nz,v9958_ctrl_loop
	ret

; ----------------------------------------------------------------------
; Routine: _v9958_io_stream_data
;
; Purpose:
;   Stream complete block to VDP VRAM data port.
; Entry:
;   HL=readable block with borrowed readable src and 16-bit length; caller
;   owns VDP setup/serialization.
; Exit:
;   Zero length no output, otherwise every byte output in order; no
;   timeout/error result.
; Clobbers:
;   AF,BC,DE,HL; IX/IY/alternate sets untouched locally.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; caller prevents asynchronous latch/status interference
;   where required.
;
;
; Algorithm details:
;   void v9958_io_stream_data(struct v9958_block *block);
;
; ----------------------------------------------------------------------
_v9958_io_stream_data::
	call	v9958_load_block
	ret	z
v9958_data_loop:
	ld	a,(hl)
	out	(KOS_V9958_DATA_PORT),a
	inc	hl
	dec	bc
	ld	a,b
	or	c
	jr	nz,v9958_data_loop
	ret

; ----------------------------------------------------------------------
; Routine: _v9958_io_stream_palette
;
; Purpose:
;   Stream complete block to VDP palette port.
; Entry:
;   HL=readable block with borrowed readable src and 16-bit length; caller
;   owns VDP setup/serialization.
; Exit:
;   Zero length no output, otherwise every byte output in order; no
;   timeout/error result.
; Clobbers:
;   AF,BC,DE,HL; IX/IY/alternate sets untouched locally.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; caller prevents asynchronous latch/status interference
;   where required.
;
;
; Algorithm details:
;   void v9958_io_stream_palette(struct v9958_block *block);
;
; ----------------------------------------------------------------------
_v9958_io_stream_palette::
	call	v9958_load_block
	ret	z
v9958_palette_loop:
	ld	a,(hl)
	out	(KOS_V9958_PALETTE_PORT),a
	inc	hl
	dec	bc
	ld	a,b
	or	c
	jr	nz,v9958_palette_loop
	ret

; ----------------------------------------------------------------------
; Routine: _v9958_io_stream_indirect
;
; Purpose:
;   Stream complete block to VDP indirect port.
; Entry:
;   HL=readable block with borrowed readable src and 16-bit length; caller
;   owns VDP setup/serialization.
; Exit:
;   Zero length no output, otherwise every byte output in order; no
;   timeout/error result.
; Clobbers:
;   AF,BC,DE,HL; IX/IY/alternate sets untouched locally.
; Stack:
;   Current mapped driver stack, normal CALL/RET; no SP switch.
; Mapping:
;   Driver code/state and all borrowed buffers remain mapped; no local DAT
;   write.
; Interrupts:
;   No local DI/EI; caller prevents asynchronous latch/status interference
;   where required.
;
;
; Algorithm details:
;   void v9958_io_stream_indirect(struct v9958_block *block);
;
; ----------------------------------------------------------------------
_v9958_io_stream_indirect::
	call	v9958_load_block
	ret	z
v9958_indirect_loop:
	ld	a,(hl)
	out	(KOS_V9958_INDIRECT_PORT),a
	inc	hl
	dec	bc
	ld	a,b
	or	c
	jr	nz,v9958_indirect_loop
	ret
