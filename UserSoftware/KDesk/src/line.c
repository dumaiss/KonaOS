/** KV_EDIT_LINE, the answer to what echo.c shows. Apart from it because of the
 * overlays. */
#include "widgets.h"

/**
 * Implementation walkthrough:
 * 1. The program had not seen the last letter on the display. It will send
 *    the line again, and this one would take the letter away.
 * 2. In the same line draw the letters before the cursor.
 * 3. More may be shown if the program has seen every key.
 */
uint8_t check_line(uint8_t i, const struct kv_packet *p)
{
    uint8_t n=0,seen=p->data.b[10],status,same;
    uint16_t column=p->data.w[2],line=p->data.w[3];
    /* Phase 1. */
    if (!window[i].records || page_map(i)) return KV_BAD;
    while (n<window[i].records && records[n].id!=p->data.b[2]) ++n;
    status=n==window[i].records || !p->data.b[2] || records[n].kind!=KV_GRID;
    same=records[n].text==line;
    page_unmap();
    if (status) return status;
    if (echo_owed && i==echo_window && n==echo_record && (int8_t)(seen-echo_key)<0) return KV_OK;
    echo_stop();
    /* Phase 2. */
    if (!same) grid_move(i,n,column,line,1);
    if (p->data.w[4]) status=list_rows(i,n,line,1,p->data.w[4]);
    if (same) grid_move(i,n,column,line,1);
    /* Phase 3. */
    if (!status && seen==keyed[window[i].owner-1]) {
        echo_window=i;
        echo_record=n;
        echo_id=p->data.b[2];
        echo_room=p->data.b[3];
    }
    return status;
}
