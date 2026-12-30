/* KonaOS libgfx: the first line of the display. */

#include "kos.h"

#include "kos/gfx.h"
#include "gfx_internal.h"

/** Another program may have moved the pointer's sprites since the last call,
 * so the next show always writes them. */
int gfx_set_origin(uint8_t line)
{
	if (!gfx_draw_ready || gfx_flush() < 0) return -KOS_EINVAL;
	gfx_v9958_io_wait_command();
	gfx_pointer_origin = line;
	gfx_pointer_sat[0] = GFX_SAT_TERMINATOR;
	gfx_v9958_io_reg(line, 23u);
	return 0;
}

int gfx_ports(struct kvideo_direct_info *info)
{
	if (!gfx_draw_ready) return -KOS_EINVAL;
	*info = gfx_state.info;
	return 0;
}
