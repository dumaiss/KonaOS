/** Capability discovery follows output only, without opening VIDEO. */
#include "con_internal.h"
#include "../con/terminal.h"

/** Report the inherited grid and withdraw semantic rendering after tee. */
int console_info(struct kconsole_info *out)
{
    int type = con_type(kos_stdout_channel());
    int state = 0;
    if (!out || !CON_RANGE(out, sizeof *out)) return -KOS_EINVAL;
    if (type == KOS_TYPE_VIDEO) {
        state = con_rescue();
        if (state < 0) return state;
    } else if (type != KOS_TYPE_SERIAL) return -KOS_ENOTSUP;
    memset(out, 0, sizeof *out);
    out->cols = TERM_COLUMNS;
    out->rows = con_grid();
    out->attr_bits = KCONSOLE_ATTR_REVERSE;
    if (type == KOS_TYPE_VIDEO && !(state & KSIO_RESCUE_TEE))
        out->flags = KCONSOLE_INFO_RENDER;
    return 0;
}
