/** Reading a field, and the cursor of a grid. Apart from update.c, which is
 * resident. */
#include "widgets.h"

uint8_t check_field(uint8_t i, uint8_t id, uint16_t *length)
{
    struct kv_widget w;
    uint8_t n=widget_find(i,id,&w);
    if (n==NONE || w.kind!=KV_INPUT || page_map(i)) return KV_BAD;
    *length=strlen((char *)(records+window[i].records)+w.text);
    memcpy(block,(char *)(records+window[i].records)+w.text,*length);
    page_unmap();
    return KV_OK;
}

uint8_t check_cursor(uint8_t i, const struct kv_packet *p)
{
    struct kv_widget w;
    uint8_t n=widget_find(i,p->data.b[2],&w);
    if (n==NONE || w.kind!=KV_GRID || p->data.b[3]>1) return KV_BAD;
    grid_move(i,n,p->data.w[2],p->data.w[3],p->data.b[3]);
    return KV_OK;
}
