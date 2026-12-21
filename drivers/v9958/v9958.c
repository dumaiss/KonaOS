/** VIDEO boot, native streams and destructive recovery. Initialization
 * disables the porch for paced writes, restores hardware WAIT before the
 * palette, then clears the 64 KiB bitmap with sprites and IE0 disabled. */
#include "kos/errno.h"
#include "driver.h"

#include "hardware.h"

#include "kos/protocol.h"

#include "v9958_driver.h"

/** Provider-owned latch shadow and drawing ownership. */
struct v9958_state v9958_state;

/**
 * Serialized 15-byte VDP command scratch; callers reset/fill it and stream
 * code register last. No concurrent renderer/device use.
 */
static uint8_t v9958_cmd[KOS_V9958_CMD_REGISTER_COUNT];

/**
 * Real-card G6 baseline from the verified bring-up sequence (R#0..R#11); R#1
 * deliberately keeps the display disabled until VRAM setup ends.
 */
static const uint8_t v9958_g6_registers[12] = {
	KOS_V9958_R0_G6,             /* R#0: M5+M3 -> GRAPHIC 6          */
	KOS_V9958_R1_DISPLAY_OFF,    /* R#1: display off during setup   */
	KOS_V9958_R2_G6,             /* R#2: page-zero baseline         */
	0x00u,                       /* R#3                             */
	0x00u,                       /* R#4                             */
	KOS_V9958_R5_SPRITE_BASE,    /* R#5/R#11 -> color/SAT bases     */
	KOS_V9958_R6_SPRITE_PATTERN, /* R#6: sprite pattern table       */
	KOS_V9958_R7_BORDER,         /* R#7: text/backdrop color        */
	KOS_V9958_R8_64K_DRAM | KOS_V9958_R8_SPRITES_OFF, /* R#8: VR=1, 64Kx4 DRAMs          */
	KOS_V9958_R9_212_INTERLACE,  /* R#9: 212 lines, interlace       */
	0x00u,                       /* R#10                            */
	KOS_V9958_R11_SPRITE_ATTR    /* R#11                            */
};

/**
 * Palette entries 0..15, encoded as (R<<4)|B then G. Index 0 black, 4 blue, 15
 * white; the console renderer uses those.
 */
static const uint8_t v9958_palette[32] = {
	0x00u, 0x00u, 0x11u, 0x01u, 0x00u, 0x06u, 0x00u, 0x07u,
	0x05u, 0x00u, 0x07u, 0x03u, 0x50u, 0x00u, 0x06u, 0x06u,
	0x70u, 0x00u, 0x73u, 0x03u, 0x70u, 0x07u, 0x74u, 0x07u,
	0x00u, 0x05u, 0x67u, 0x00u, 0x55u, 0x05u, 0x77u, 0x07u
};

/**
 * Stream one borrowed stack byte to palette port with current native WAIT
 * setup. No error result or state ownership transfer; caller serializes VDP
 * two-byte protocol.
 */
static void v9958_write_palette_byte(uint8_t value)
{
	struct v9958_block block;

	block.src = &value;
	block.length = 1u;
	v9958_io_stream_palette(&block);
}

/**
 * Preserve route D0, set porch-off D1 in shadow/hardware latch, then software
 * bootstrap delay. Caller owns serialized VDP setup and uses paced accesses
 * while WAIT unavailable; no IRQ-source claim/status.
 */
static void v9958_porch_off(void)
{
	uint8_t value = (uint8_t)((v9958_state.config_shadow &
				   KOS_V9958_CONFIG_INT_ROUTE) |
				  KOS_V9958_CONFIG_PORCH_OFF);

	v9958_state.config_shadow = value;
	v9958_io_latch_write(value);
	v9958_io_bootstrap_delay();
}

/**
 * Preserve interrupt-route D0 while clearing porch-off D1 in shadow and
 * hardware latch. WAIT must already be enabled; no IRQ-source ownership
 * change.
 */
static void v9958_porch_on(void)
{
	uint8_t value = (uint8_t)(v9958_state.config_shadow &
				  KOS_V9958_CONFIG_INT_ROUTE);

	v9958_state.config_shadow = value;
	v9958_io_latch_write(value);
}

/**
 * Wait previous VDP command, select R17 and stream 15 readable borrowed
 * command bytes R32..R46, starting operation with last byte. Caller fills all
 * fields/serializes shared engine; no ownership transfer, timeout or result.
 */
static void v9958_start_command(const uint8_t *cmd)
{
	struct v9958_block block;

	v9958_io_wait_command();
	v9958_io_reg(KOS_V9958_CMD_REGISTER_BASE, KOS_V9958_REG_R17);
	block.src = cmd;
	block.length = KOS_V9958_CMD_REGISTER_COUNT;
	v9958_io_stream_indirect(&block);
}

/* --- display state ------------------------------------------------------ */

/**
 * Disable porch and clear origin, then paced WAIT-off/DRAM/stop-command writes
 * followed by display-off baseline and all selectors/scroll registers.
 * Serialized init/reset owns hardware; no result or validation. Palette/VRAM
 * and display enable occur only in later phases.
 */
static void v9958_init_g6(void)
{
	uint8_t i;

	v9958_porch_off();

	v9958_io_reg_paced(KOS_V9958_R25_WAIT_OFF, KOS_V9958_REG_R25);
	v9958_io_reg_paced(KOS_V9958_R8_64K_DRAM, KOS_V9958_REG_R8);

	/*
	 * A warm boot may follow a program that left a command active.
	 */
	v9958_io_reg_paced(0x00u, KOS_V9958_REG_R46);

	for (i = 0u; i < 12u; ++i) {
		v9958_io_reg_paced(v9958_g6_registers[i], i);
	}

	/*
	 * Explicitly establish every selector/latch used by later helpers; R#26/R#27
	 * are horizontal-scroll state that survives a warm boot.
	 */
	v9958_io_reg_paced(0x00u, KOS_V9958_REG_R14);
	v9958_io_reg_paced(KOS_V9958_R15_STATUS2, KOS_V9958_REG_R15);
	v9958_io_reg_paced(0x00u, KOS_V9958_REG_R16);
	v9958_io_reg_paced(0x00u, KOS_V9958_REG_R17);
	v9958_io_reg_paced(0x00u, KOS_V9958_REG_R18);
	v9958_io_reg_paced(KOS_V9958_R23_TEXT_BASE, KOS_V9958_REG_R23);
	v9958_io_reg_paced(0x00u, KOS_V9958_REG_R26);
	v9958_io_reg_paced(0x00u, KOS_V9958_REG_R27);
}

/**
 * Enable R25 WTE with paced register write before re-enabling porch. Caller
 * has completed display-off baseline and owns latch shadow; preserves route
 * D0. No result/timeout.
 */
static void v9958_enable_hardware_wait(void)
{
	v9958_io_reg_paced(KOS_V9958_R25_WAIT_ON, KOS_V9958_REG_R25);
	v9958_porch_on();
}

/**
 * Program all 16 selected palette entries from immutable 32-byte table with
 * per-byte pacing after native WAIT enabled. Caller owns VDP/latch and
 * bring-up order; no validation, acknowledgment or rollback.
 */
static void v9958_init_palette(void)
{
	uint8_t i;

	for (i = 0u; i < 16u; ++i) {
		v9958_io_reg_paced(i, KOS_V9958_REG_R16);
		v9958_write_palette_byte(v9958_palette[(uint16_t)i * 2u]);
		v9958_io_bootstrap_delay();
		v9958_write_palette_byte(
			v9958_palette[(uint16_t)i * 2u + 1u]);
		v9958_io_bootstrap_delay();
	}
}

/**
 * Set circular origin 0/R23, build whole 256-line HMMV fill using the
 * default background, start/wait completion. Serialized reset owns
 * scratch/engine; no result/timeout or cursor reset here.
 */
static void v9958_clear_screen(void)
{
	uint8_t i;

	v9958_io_reg(KOS_V9958_R23_TEXT_BASE, KOS_V9958_REG_R23);
	for (i = 0u; i < KOS_V9958_CMD_REGISTER_COUNT; ++i) {
		v9958_cmd[i] = 0x00u;
	}
	v9958_cmd[V9958_CMD_NX_LO] = V9958_CLEAR_WIDTH_LO;
	v9958_cmd[V9958_CMD_NX_HI] = V9958_CLEAR_WIDTH_HI;
	v9958_cmd[V9958_CMD_NY_LO] = V9958_CLEAR_HEIGHT_LO;
	v9958_cmd[V9958_CMD_NY_HI] = V9958_CLEAR_HEIGHT_HI;
	v9958_cmd[V9958_CMD_COLOR] = V9958_CLEAR_COLOR;
	v9958_cmd[V9958_CMD_CODE] = V9958_CMD_HMMV;
	v9958_start_command(v9958_cmd);
	v9958_io_wait_command();
}

/**
 * Reinitialize complete display in strict order: paced baseline with display
 * off, enable hardware WAIT/porch, palette, bitmap, command
 * completion, display on. Preserve route shadow. Return V9958_OK
 * unconditionally; hardware wait can block and no active failure detection
 * exists. Serialized reset/boot owns peripheral state.
 */
static int v9958_init_display(void)
{
	v9958_init_g6();
	v9958_enable_hardware_wait();
	v9958_init_palette();
	v9958_clear_screen();
	v9958_io_wait_command(); /* present */
	v9958_io_reg(KOS_V9958_R1_DISPLAY_ON, KOS_V9958_REG_R1);
	return V9958_OK;
}

/**
 * Require nonnull state or ENODEV. For five native port streams require
 * nonnull payload/nonzero length then stream full 16-bit block; caller owns
 * visible readable bytes/VDP serialization. PRESENT requires length 0, waits for
 * command completion; RESET length 0 runs full display reset. Return
 * 0/helper status, EINVAL malformed or ENOTSUP unknown. No exclusive check in
 * this core primitive and no hardware timeout/rollback.
 *
 * Implementation walkthrough:
 * 1. Require initialized state before native operation decoding.
 * 2. Validate streaming payload before any port I/O; select full 16-bit
 * stream.
 * 3. Wait for command completion; reset has
 * separate zero-length contract.
 */
int v9958_send(void *vstate, uint8_t operation, const void *payload,
	       uint16_t length)
{
	struct v9958_state *state = (struct v9958_state *)vstate;
	struct v9958_block block;

	/*
	 * Phase 1 — Require initialized state before native operation decoding.
	 */
	if (state == (struct v9958_state *)0) {
		return (-KOS_ENODEV);
	}

	/*
	 * Phase 2 — Validate streaming payload before any port I/O; select full
	 * 16-bit stream.
	 */
	switch (operation) {
	case KVIDEO_CTRL_WRITE:
	case KVIDEO_DATA_WRITE:
	case KVIDEO_DATA_BLOCK:
	case KVIDEO_PALETTE_WRITE:
	case KVIDEO_INDIRECT_WRITE:
		/*
		 * Validate before any I/O: a malformed request must cause no port writes.
		 * The full 16-bit length is streamed.
		 */
		if (payload == (const void *)0 || length == 0u) {
			return (-KOS_EINVAL);
		}
		block.src = (const uint8_t *)payload;
		block.length = length;
		switch (operation) {
		case KVIDEO_CTRL_WRITE:
			v9958_io_stream_ctrl(&block);
			break;
		case KVIDEO_DATA_WRITE:
		case KVIDEO_DATA_BLOCK:
			v9958_io_stream_data(&block);
			break;
		case KVIDEO_PALETTE_WRITE:
			v9958_io_stream_palette(&block);
			break;
		default:
			v9958_io_stream_indirect(&block);
			break;
		}
		return 0;
	/*
	 * Phase 3 — Wait for command completion; reset has
	 * separate zero-length contract.
	 */
	case KVIDEO_PRESENT:
		if (length != 0u) {
			return (-KOS_EINVAL);
		}
		/*
		 * PRESENT synchronizes commands already submitted.
		 */
		v9958_io_wait_command();
		return 0;
	case KVIDEO_RESET:
		if (length != 0u) {
			return (-KOS_EINVAL);
		}
		return v9958_display_reset();
	default:
		return (-KOS_ENOTSUP);
	}
}

/** Reset to a safe blank display. Does not alter provider ownership. */
int v9958_display_reset(void)
{
    return v9958_init_display();
}

/** Seed the interrupt route shadow before first display setup. */
int v9958_display_bringup(void)
{
    v9958_state.config_shadow = 0;
    return v9958_init_display();
}
