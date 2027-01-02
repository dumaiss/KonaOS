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

/** A larger window shows lines before the old first one. */
void list_resized(uint8_t i)
{
    uint8_t k;
    uint16_t old,end;
    if (!window[i].records || page_map(i)) return;
    for (k=0; k<LISTS; ++k) {
        if (!LIST(k)->at) continue;
        aim(i,LIST(k)->record);
        old=what->pos;
        if (old<=last_top()) continue;
        ((struct kv_widget *)what)->pos=last_top();
        end=what->pos+ls->rows;
        if (end>old) end=old;
        if (end>what->count) end=what->count;
        for (; end>what->pos; ) *row_at(ls,--end)=MISSING;
        window[i].want_rows=1;
    }
    page_unmap();
}
