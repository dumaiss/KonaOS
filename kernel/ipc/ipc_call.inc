; -----------------------------------------------------------------------------
; Channel call: register ABI, table layouts and limits (kernel/ipc/ipc_call.asm).
;
; The register message, the buffer word and the refusal errno values are
; the call contract; the channel, endpoint and descriptor rows are private
; to the dispatcher.
; -----------------------------------------------------------------------------

; kos_abi.inc is generated from abi/kos/errno.h (KOS_E*) and
; kernel/include/process.h (PROCESS_NO_PROCESS) by the build.
	.include "kos_abi.inc"

; ---- buffer word (IY) ---------------------------------------------------------
; 0 = no buffer.  Bits 0-12: length 1-4096.  Bit 13: forward (a provider names
; a sub-range of its own request; refused from a user).  Bits 14-15: direction.
IPC_BUF_LENGTH_HIGH_MASK = 0x1F		; bits 8-12 of the length, in IY's high byte
IPC_BUF_FORWARD_BIT     = 5		; bit 13, as a bit of IY's high byte
IPC_BUF_MAX             = 0x1000	; 4096 bytes: one buffer spans at most two pages
IPC_DIR_IN              = 1		; the provider reads the buffer
IPC_DIR_OUT             = 2		; the provider writes the buffer
IPC_DIR_INOUT           = 3

; Lowest and end (exclusive) logical address of a user buffer: page zero's
; low area, common and E000h-FFFFh are never lent.
IPC_USER_LOW_PAGE       = 0x01		; buffer address >= 0100h
IPC_USER_END_HIGH       = 0xE0		; buffer end <= E000h

; ---- caller identity (A at provider entry) ------------------------------------
; A user's pid (0-6), or IPC_CALLER_PROVIDER | the calling endpoint for a
; provider's peer call; IPC_CALLER_PROVIDER alone for the nucleus.
IPC_CALLER_PROVIDER     = 0x80

; ---- request token (IX at provider entry) -------------------------------------
; Bits 13-15: the request index (the descriptor slot).  Bits 0-12 are zero
; at entry; a forward adds its offset there.
IPC_TOKEN_SHIFT         = 13

; ---- refusals (carry set, A = errno from abi/kos/errno.h) --------------------
IPC_EINVAL              = KOS_EINVAL	; bad channel, buffer, token or range
IPC_ENODEV              = KOS_ENODEV	; absent endpoint
IPC_EBUSY               = KOS_EBUSY	; not accepted now; nothing happened; retry is safe
IPC_ENOSPC              = KOS_ENOSPC	; nesting depth exhausted

; ---- channel table: IPC_CH_ROWS rows of IPC_CH_SIZE bytes ------------------
; A handle is tag = generation << 5 | row.  Bind issues generations 1-7, so
; no handle below 20h is ever issued.  A free row keeps its tag and has owner
; IPC_CH_FREE.  Invariant: no running process has pid FFh.  FFh is
; PROCESS_NO_PROCESS, the value _process_running_pid holds while no process
; runs; no user code (so no RST 20h) runs then, so a free row fails the
; owner compare whatever its tag.  The assembly check below ties the two.
IPC_CH_ROWS             = 24
IPC_CH_SIZE             = 4
IPC_CH_TAG              = 0
IPC_CH_OWNER            = 1
IPC_CH_ENDPOINT         = 2		; bits 0-3 endpoint index; bit 7 exclusive bind
IPC_CH_OBJECT           = 3		; the bound instance, passed to the provider in C
IPC_CH_ROW_MASK         = 0x1F
IPC_CH_ENDPOINT_MASK    = 0x0F
IPC_CH_FREE             = 0xFF
	.ifne	IPC_CH_FREE - PROCESS_NO_PROCESS
	.error	1	; the free-row owner must be the no-process pid
	.endif

; ---- endpoint table: IPC_EP_ROWS rows of IPC_EP_SIZE bytes -----------------
; An empty row has CODE3 = 0.  DATA5/DATA6 = 0: the endpoint declares no
; page in that window.
IPC_EP_ROWS             = 16
IPC_EP_SIZE             = 8
IPC_EP_CODE3            = 0
IPC_EP_CODE4            = 1
IPC_EP_DATA5            = 2
IPC_EP_DATA6            = 3
IPC_EP_ENTRY            = 4		; little-endian handler address
IPC_EP_FLAGS            = 6
IPC_EP_BUSY             = 7		; active requests on this endpoint
IPC_EP_REENTRANT_BIT    = 0

; ---- requests -----------------------------------------------------------------
; One request per nesting level; a slot describes that request's buffer.
; Byte 7 is reserved and never read.
IPC_MAX_DEPTH           = 4
IPC_SLOT_SIZE           = 8
IPC_SLOT_ADDR           = 0		; caller logical address
IPC_SLOT_LENGTH         = 2		; 0 = no buffer
IPC_SLOT_DIR            = 4
IPC_SLOT_PAGE0          = 5		; physical page of the address's logical page
IPC_SLOT_PAGE1          = 6		; physical page of the next logical page
IPC_SLOT_IMAGE          = 7		; bytes of a prepared slot (kos_ipc_nucleus)
