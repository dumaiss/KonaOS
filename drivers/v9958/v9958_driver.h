/** Private VIDEO hardware, recovery and lease state. */
#ifndef KONAOS_DRIVERS_V9958_DRIVER_H
#define KONAOS_DRIVERS_V9958_DRIVER_H

#include "driver.h"
#include "kos/protocol.h"

/* --- Command-engine register block (R#32..R#46 via the indirect port) -
 *
 * Offsets inside the 15-byte block; R#46 is last and starts the command.
 * HMMV = fill rectangle, HMMM = copy rectangle.  These are the command
 * codes used by the reference renderer and clear/cursor setup. */

#define V9958_CMD_SX_LO  0u
#define V9958_CMD_SX_HI  1u
#define V9958_CMD_SY_LO  2u
#define V9958_CMD_SY_HI  3u
#define V9958_CMD_DX_LO  4u
#define V9958_CMD_DX_HI  5u
#define V9958_CMD_DY_LO  6u
#define V9958_CMD_DY_HI  7u
#define V9958_CMD_NX_LO  8u
#define V9958_CMD_NX_HI  9u
#define V9958_CMD_NY_LO  10u
#define V9958_CMD_NY_HI  11u
#define V9958_CMD_COLOR  12u
#define V9958_CMD_ARG    13u
#define V9958_CMD_CODE   14u

#define V9958_CMD_HMMV   0xC0u
#define V9958_CMD_HMMM   0xD0u
#define V9958_CMD_LMMV   0x80u
#define V9958_CMD_EOR    0x03u
/**
 * VDP dot-fill EOR command encoding used for cell inversion, independent of
 * HMMV packed-byte fills.
 */
#define V9958_CMD_LMMV_EOR (V9958_CMD_LMMV | V9958_CMD_EOR)

/*
 * Clear-screen fill: the full 256-line page-zero bitmap in the default
 * background (palette index 4, packed byte 44h).
 */
#define V9958_CLEAR_WIDTH_LO  0x00u
#define V9958_CLEAR_WIDTH_HI  0x02u /* 512 pixels                          */
#define V9958_CLEAR_HEIGHT_LO 0x00u
#define V9958_CLEAR_HEIGHT_HI 0x01u /* 256 lines                           */
#define V9958_CLEAR_COLOR     0x44u
#define V9958_FILL_COLOR_REVERSE 0xFFu /* white background (reverse video) */
#define V9958_COLOR_NORMAL  0x04u
#define V9958_COLOR_REVERSE 0x0Fu
/**
 * Four-bit blue/white palette-index XOR for LMMV EOR in GRAPHIC6; not a packed
 * two-pixel byte.
 */
#define V9958_INVERT_COLOR  (V9958_COLOR_NORMAL ^ V9958_COLOR_REVERSE)
/*
 * The packed fill bytes are the 4-bit pixel repeated in both nibbles; a
 * palette change must change all four names together.
 */
#if defined(__SDCC)
_Static_assert(V9958_CLEAR_COLOR ==
	       ((V9958_COLOR_NORMAL << 4) | V9958_COLOR_NORMAL),
	       "the clear colour packs the normal pixel twice");
_Static_assert(V9958_FILL_COLOR_REVERSE ==
	       ((V9958_COLOR_REVERSE << 4) | V9958_COLOR_REVERSE),
	       "the reverse fill packs the reverse pixel twice");
#endif

/**
 * --- Port-call ABI with v9958_io.asm ---------------------------------- All
 * single-byte port writes are issued by the stream primitives; the caller
 * stages its byte in this block. The assembler consumes `src` at offsets
 * 0..1 and `length` (little-endian, 1..65535) at offsets 2..3; the layout is
 * part of the driver-private ABI.
 */
struct v9958_block {
	const uint8_t *src;
	uint16_t length;
};

#if defined(__SDCC)
_Static_assert(sizeof(struct v9958_block) == 4,
	       "v9958_block must be 4 packed bytes");
_Static_assert(__builtin_offsetof(struct v9958_block, length) == 2,
	       "v9958_block length offset");
#endif /* __SDCC */

/**
 * v9958_io.asm entry points.
 */
void v9958_io_bootstrap_delay(void);
/**
 * Write value to VDP register reg with bootstrap software delay and a two-byte
 * command latch. Caller serializes VDP state; assembly preserves entry IFF and
 * does not allocate or report hardware failure.
 */
void v9958_io_reg_paced(uint8_t value, uint8_t reg);
/**
 * Write value/reg pair to VDP command port under captured DI/IFF restoration.
 * Caller has native WAIT configured and serializes register/latch use; no
 * status or mapping change.
 */
void v9958_io_reg(uint8_t value, uint8_t reg);
/**
 * Poll command-engine busy using selected status 2 unless exclusive status 0
 * mode suppresses poll; caller has valid VDP setup. No timeout/error result or
 * allocation; hardware noncompletion can block.
 */
void v9958_io_wait_command(void);
/**
 * Write value directly to configuration latch. Caller maintains matching
 * config_shadow and orders porch/WAIT/interrupt routing; primitive has no
 * validation or IFF change.
 */
void v9958_io_latch_write(uint8_t value);
/**
 * Stream full nonzero block length from borrowed readable src to
 * command/control port using assembly helper. Caller validates block and VDP
 * setup/serialization; assembly stream does not mask interrupts. No
 * timeout/failure or source ownership transfer.
 */
void v9958_io_stream_ctrl(struct v9958_block *block);
/**
 * Stream full nonzero block length from borrowed readable src to VRAM data
 * port using assembly helper. Caller validates block and VDP
 * setup/serialization; assembly stream does not mask interrupts. No
 * timeout/failure or source ownership transfer.
 */
void v9958_io_stream_data(struct v9958_block *block);
/**
 * Stream full nonzero block length from borrowed readable src to palette port
 * using assembly helper. Caller validates block and VDP setup/serialization;
 * assembly stream does not mask interrupts. No timeout/failure or source
 * ownership transfer.
 */
void v9958_io_stream_palette(struct v9958_block *block);
/**
 * Stream full nonzero block length from borrowed readable src to indirect
 * register port using assembly helper. Caller validates block and VDP
 * setup/serialization; assembly stream does not mask interrupts. No
 * timeout/failure or source ownership transfer.
 */
void v9958_io_stream_indirect(struct v9958_block *block);

/** Serialized provider state. Interrupt acknowledgment is independent. */
struct v9958_state {
    uint8_t config_shadow;
    uint8_t exclusive;
};
extern struct v9958_state v9958_state;
#define V9958_OK 0
/** Establish the initial hardware route and safe blank screen. */
int v9958_display_bringup(void);
/** Clear the bitmap and disable sprites and IRQ on destructive recovery. */
int v9958_display_reset(void);

/**
 * Increment boot marker and invoke initial display bring-up, ignoring its
 * result. Caller supplies masked boot-domain mapping/common stack and
 * initialized image/BSS; no bootstrap API or retained caller pointer.
 */
void v9958_boot_entry(void);

/**
 * Channel-call handler (the generated shim's body): native I/O and exclusive lifecycle. Claim VDP IRQ before publishing hold; release
 * disables frame interrupts before reset or quiescent preservation, then
 * checks IRQ release. Ambiguous cleanup or epoch exhaustion quarantines
 * acquisition with EIO. Return helper errors/count, EBUSY duplicate/claim
 * refusal, EINVAL unknown operation. No provider unload or rollback of
 * partial VRAM changes.
 */
int16_t v9958_driver_dispatch(struct kos_request *r);
/**
 * Claim the VDP frame interrupt for v9958_vblank_irq. Return 0, or the
 * executive's refusal.
 */
int8_t v9958_vblank_claim(void);
/** Retain the IRQ and event callbacks in the resident module. */
uint8_t v9958_driver_init(const struct driver_boot *boot);
/** Submit a validated native stream, wait or reset. */
int v9958_send(void *state, uint8_t operation, const void *payload, uint16_t length);
extern volatile uint8_t v9958_boot_runs;

#endif
