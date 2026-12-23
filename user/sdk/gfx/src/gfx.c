/* KonaOS graphics lifecycle and process-local state. Exclusive
 * bind/type/direct-info negotiation precedes direct port access. Close
 * waits submitted hardware work, attempts unbind and discards queued work;
 * provider refusal is ignored. Mode metadata survives local close and is
 * not a current-session initialization certificate.
 */

#include "kos.h"

#include "kos/protocol.h"
#include "kos/gfx.h"
#include "gfx_internal.h"

/**
 * Process-local VIDEO lifecycle/mode metadata. gfx_open/close own the
 * handle; mode values are retained across close and require explicit
 * set_mode per session.
 */
struct gfx_state gfx_state;
uint8_t gfx_released;

/**
 * Issue DIRECT_INFO through the live VIDEO handle with info as the request's
 * OUT buffer, which the driver fills; return 0 or the provider/structural
 * failure unchanged.
 */
static int gfx_call_direct_info(struct kvideo_direct_info *info)
{
	struct kos_msg msg;
	int result;

	msg.op = KVIDEO_OP_DIRECT_INFO;
	msg.de = 0u;
	msg.hl = 0u;
	msg.buffer = info;
	msg.word = KOS_IPC_BUF_WORD(KOS_IPC_DIR_OUT,
				    sizeof(struct kvideo_direct_info));
	result = kos_call((unsigned char)gfx_state.video_handle, &msg);
	return result < 0 ? result : 0;
}

/**
 * Acquire exclusive VIDEO ownership, validate object type and backend
 * version, mirror ports and install the RAM font. Refusals after bind call
 * gfx_close; unbind failure is ignored. Caller sets a mode after every
 * successful open, since retained mode metadata is not cleared here.
 *
 * Implementation walkthrough:
 * 1. Reject a second owner before acquiring VIDEO.
 * 2. Acquire the handle before requesting its direct-port contract.
 * 3. Publish validated backend state and install process font workspace.
 */
int gfx_open(void)
{
    /* The serialized opener owns this reply until it either rejects it or
     * copies it to gfx_state. A failed request never reads stale bytes. */
    static struct kvideo_direct_info info;
	unsigned char type = 0u;
	int handle;
	int result;

	/* Phase 1 — Reject a second owner before acquiring VIDEO. */
	if (gfx_state.video_handle != 0) {
		return -KOS_EBUSY;
	}
	/* Phase 2 — Acquire the handle before requesting its direct-port contract. */
	handle = bind("/dev/video", KOS_BIND_EXCLUSIVE, &type);
	if (handle < 0) {
		return handle;
	}
	gfx_state.video_handle = handle;
	if (type != KOS_TYPE_VIDEO) {
		gfx_close();
		return -KOS_EINVAL;
	}
	result = gfx_call_direct_info(&info);
	if (result < 0) {
		gfx_close();
		return result;
	}
	if (info.version != KVIDEO_DIRECT_INFO_VERSION ||
	    info.backend != KVIDEO_BACKEND_V9958) {
		gfx_close();
		return -KOS_ENOTSUP;
	}
	/* Phase 3 — Publish validated backend state and install process font workspace. */
	gfx_state.backend = info.backend;
	gfx_state.caps = info.flags;
	gfx_state.info = info;
	/* The drawing assembly reaches the ports through the mirrored
	 * bytes from here on. */
	v9958_load_ports(&gfx_state.info);
	/* No upload survives a close: the pointer's SAT write waits only
	 * while the stream owns the VRAM address. */
	gfx_upload_active = 0u;
	/* The RAM font starts from the built-in (gfx_font.c). */
	gfx_font_install();
	gfx_draw_open = 1u;
	return 0;
}

/**
 * Wait for an already running engine command when mode_set is nonzero,
 * attempt unbind, and clear local ownership/drawing/batch flags. Pending
 * queued records are discarded; mode metadata is retained. The unbind
 * result is retained privately and does not certify provider health.
 *
 * Implementation walkthrough:
 * 1. Skip absent ownership; otherwise wait only for submitted hardware
 * work.
 * 2. Attempt provider release before clearing the local handle.
 * 3. Discard queued records without submitting them.
 */
void gfx_close(void)
{
	/* Phase 1 — Skip absent ownership; otherwise wait only for submitted hardware work. */
	if (gfx_state.video_handle == 0) {
		return;
	}
	/* The release hands the screen back to the console: finish any
	 * command still drawing, so the engine is idle for the console's
	 * bring-up. */
	if (gfx_state.mode_set != 0u) {
		gfx_v9958_io_wait_command();
	}
	/* Phase 2 — Attempt provider release before clearing the local handle. */
	gfx_released = unbind((unsigned char)gfx_state.video_handle) == 0;
	gfx_state.video_handle = 0;
	gfx_draw_open = 0u;
	gfx_draw_ready = 0u;
	gfx_draw_shape = 0u;
	/* The queue dies with the handle: whatever was pending never
	 * runs, and the next open starts an empty batch. */
	/* Phase 3 — Discard queued records without submitting them. */
	gfx_batch_depth = 0u;
	gfx_batch_count = 0u;
}

/**
 * Copy the retained mode metadata into caller storage only after
 * nonnull/open/mode_set checks. A successful reopen still requires
 * gfx_set_mode before this metadata describes that session.
 */
int gfx_get_info(struct gfx_info *info)
{
	if (info == (struct gfx_info *)0) {
		return -KOS_EINVAL;
	}
	if (gfx_state.video_handle == 0 || gfx_state.mode_set == 0u) {
		return -KOS_EINVAL;
	}
	info->mode = (enum gfx_mode)gfx_state.mode;
	info->width = gfx_state.width;
	info->height = gfx_state.height;
	info->bpp = gfx_state.bpp;
	info->page = gfx_state.shown_page;
	return 0;
}
