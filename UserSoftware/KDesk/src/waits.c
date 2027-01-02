/** For input_next. Apart from lists.c because of the overlays. */
#include "widgets.h"

uint8_t list_waits(uint8_t i)
{
    uint8_t n=window[i].focus,waits=0;
    if (n==NONE || !window[i].records || page_map(i)) return 0;
    aim(i,n);
    if (what->kind==KV_LIST) waits=window[i].want_rows || ls->asked_rows ? 2 : 1;
    page_unmap();
    return waits;
}
