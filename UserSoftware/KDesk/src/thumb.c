/** The thumb of a scrollbar follows the mouse. Apart from lists.c because of the
 * overlays. */
#include "widgets.h"

uint16_t list_drag(uint8_t i, uint8_t n, int x, int y, int grab)
{
    int top;
    uint16_t room,was=0;
    if (page_map(i)) return 0;
    aim(i,n);
    measure_track(what->pos);
    if (track.size) {
        room=track.bottom-track.top-track.size;
        top=(across() ? x : y)-grab-track.top;
        if (top<0) top=0;
        if ((uint16_t)top>room) top=room;
        was=drag_pos;
        drag_pos=room ? scale(top,track.most,room) : 0;
        dragging=1;
        /* The value of a scrollbar changes at once. */
        if (was!=drag_pos && what->kind!=KV_SCROLLBAR) show(PART_BAR);
        dragging=0;
        was=drag_pos;
    }
    page_unmap();
    return was;
}
