/** KV_SET_ITEM. Apart from update.c, which is resident. */
#include "widgets.h"

uint8_t check_item(uint8_t i, uint16_t command, uint8_t flags)
{
    uint8_t *p,m,k,found=0;
    if (flags>3 || !command || !window[i].menus || page_map(i)) return KV_BAD;
    p=(uint8_t *)records+PAGE_MENUS+1;
    for (m=window[i].menus; m; --m) {
        while (*p++) ;
        for (k=*p++; k; --k) {
            uint16_t c=p[0]|p[1]<<8;
            p+=2;
            if (!c) continue;
            if (c==command) {
                *p=flags;
                found=1;
            }
            p+=3;
            while (*p++) ;
        }
    }
    page_unmap();
    return found ? KV_OK : KV_BAD;
}
