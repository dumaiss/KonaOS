; diaggate.asm: SDK entry contracts and ordered implementation below.

	.module kos_diaggate

	.globl _diag_mem_read
	.globl _diag_mem_write
	.globl _diag_io_in
	.globl _diag_io_out
	.globl _diag_system_info
	.globl _exe_runtime_error
	.globl _kos_scratch

SYS_DIAG_MEM_READ    = 0x28
SYS_DIAG_MEM_WRITE   = 0x29
SYS_DIAG_IO_IN       = 0x2A
SYS_DIAG_IO_OUT      = 0x2B
SYS_DIAG_SYSTEM_INFO = 0x2D

; The system-info record's size (abi/kos/diag.h's
; KOS_DIAG_SYSTEM_INFO_SIZE): the platform constants plus the interrupt
; executive's dispatch counters.  The scratch is 16 bytes, so the
; record's nine bytes leave room for the caller's pointer above them.
DIAG_SYSTEM_INFO_SIZE = 9

	.area _CODE

; ----------------------------------------------------------------------
; Routine: _diag_mem_read
; Purpose:
;   Marshal recovery byte read in current caller mapping.
; Entry:
;   HL=readable two-byte request, current caller mapping and valid stack.
; Exit:
;   DE=read byte/write0 or negative errno.
; Clobbers:
;   AF, BC, DE, HL
; Stack:
;   Uses caller CALL/return stack; no local stack selection. Local pushes and
;   callee cleanup are described in Entry/Exit and adjacent code.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI; RST30 restores caller saved map/IFF. Shared low-data
;   scratch/requests require serialized wrapper use.
; Invariants:
;   LDIR copies the complete request to shared low scratch before RST30.
; ----------------------------------------------------------------------
_diag_mem_read::
	ld	de,#_kos_scratch
	ld	bc,#2
	ldir
	ld	a,#SYS_DIAG_MEM_READ
	ld	hl,#_kos_scratch
	rst	0x30
	jp	c,_exe_runtime_error
	ex	de,hl
	ret

; ----------------------------------------------------------------------
; Routine: _diag_mem_write
; Purpose:
;   Marshal recovery byte write in current caller mapping.
; Entry:
;   HL=readable three-byte request, current caller mapping and valid stack.
; Exit:
;   DE=read byte/write0 or negative errno.
; Clobbers:
;   AF, BC, DE, HL
; Stack:
;   Uses caller CALL/return stack; no local stack selection. Local pushes and
;   callee cleanup are described in Entry/Exit and adjacent code.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI; RST30 restores caller saved map/IFF. Shared low-data
;   scratch/requests require serialized wrapper use.
; Invariants:
;   LDIR copies the complete request to shared low scratch before RST30.
; ----------------------------------------------------------------------
_diag_mem_write::
	ld	de,#_kos_scratch
	ld	bc,#3
	ldir
	ld	a,#SYS_DIAG_MEM_WRITE
	ld	hl,#_kos_scratch
	rst	0x30
	jp	c,_exe_runtime_error
	ex	de,hl
	ret

; ----------------------------------------------------------------------
; Routine: _diag_io_in
; Purpose:
;   Marshal recovery I/O port read.
; Entry:
;   HL=readable port request (one/two bytes).
; Exit:
;   DE=sampled byte/0 or negative errno.
; Clobbers:
;   AF, DE, HL
; Stack:
;   Uses caller CALL/return stack; no local stack selection. Local pushes and
;   callee cleanup are described in Entry/Exit and adjacent code.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI; RST30 restores caller saved map/IFF. Shared low-data
;   scratch/requests require serialized wrapper use.
; Invariants:
;   Stage request in shared scratch before RST30. Kernel rejects ports<10h;
;   accepted port effects are raw recovery access, no exclusive-device
;   validation.
; ----------------------------------------------------------------------
_diag_io_in::
	ld	a,(hl)
	ld	(_kos_scratch),a
	ld	a,#SYS_DIAG_IO_IN
	ld	hl,#_kos_scratch
	rst	0x30
	jp	c,_exe_runtime_error
	ex	de,hl
	ret

; ----------------------------------------------------------------------
; Routine: _diag_io_out
; Purpose:
;   Marshal recovery I/O port write.
; Entry:
;   HL=readable port request (one/two bytes).
; Exit:
;   DE=sampled byte/0 or negative errno.
; Clobbers:
;   AF, DE, HL
; Stack:
;   Uses caller CALL/return stack; no local stack selection. Local pushes and
;   callee cleanup are described in Entry/Exit and adjacent code.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI; RST30 restores caller saved map/IFF. Shared low-data
;   scratch/requests require serialized wrapper use.
; Invariants:
;   Stage request in shared scratch before RST30. Kernel rejects ports<10h;
;   accepted port effects are raw recovery access, no exclusive-device
;   validation.
; ----------------------------------------------------------------------
_diag_io_out::
	ld	a,(hl)
	ld	(_kos_scratch),a
	inc	hl
	ld	a,(hl)
	ld	(_kos_scratch+1),a
	ld	a,#SYS_DIAG_IO_OUT
	ld	hl,#_kos_scratch
	rst	0x30
	jp	c,_exe_runtime_error
	ex	de,hl
	ret

; ----------------------------------------------------------------------
; Routine: _diag_system_info
; Purpose:
;   Copy nine-byte system/IRQ snapshot without overwriting output-pointer
;   stash.
; Entry:
;   HL=writable nine-byte output; valid permanent stack.
; Exit:
;   DE=9 or negative errno.
; Clobbers:
;   AF, BC, DE, HL
; Stack:
;   Uses caller CALL/return stack; no local stack selection. Local pushes and
;   callee cleanup are described in Entry/Exit and adjacent code.
; Mapping:
;   Code, referenced data and stack must be visible in current process
;   mapping; no local DAT writes.
; Interrupts:
;   No local DI/EI; RST30 restores caller saved map/IFF. Shared low-data
;   scratch/requests require serialized wrapper use.
; Invariants:
;   Pointer stash scratch+14 is outside returned0..8. No local pointer
;   validation; singleton scratch requires serialized use.
; ----------------------------------------------------------------------
_diag_system_info::
	ld	(_kos_scratch+14),hl
	ld	a,#SYS_DIAG_SYSTEM_INFO
	ld	hl,#_kos_scratch
	rst	0x30
	jp	c,_exe_runtime_error
	ld	de,(_kos_scratch+14)
	ld	hl,#_kos_scratch
	ld	bc,#DIAG_SYSTEM_INFO_SIZE
	ldir
	ld	de,#DIAG_SYSTEM_INFO_SIZE
	ret
