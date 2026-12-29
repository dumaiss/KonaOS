/** Changes of single widgets, and menus. Apart from check.c because of its
 * size. */
#include "widgets.h"

/** Copy the record of this id. Return its index or NONE. */
static uint8_t find(uint8_t i, uint8_t id, struct kv_widget *w)
{
    uint8_t n;
    if (!id || !window[i].records || page_map(i)) return NONE;
    for (n=0; n<window[i].records && records[n].id!=id; ++n) ;
    if (n<window[i].records) *w=records[n];
    else n=NONE;
    page_unmap();
    return n;
}

static void store(uint8_t i, uint8_t n, const struct kv_widget *w)
{
    if (page_map(i)) return;
    records[n]=*w;
    page_unmap();
}

/**
 * Implementation walkthrough:
 * 1. Check everything first. A count is the room of a text, unless it
 *    belongs to a list or a gauge.
 * 2. Flags may uncover or hide what lies around the widget.
 * 3. Lists draw their own changes, everything else as a whole.
 */
uint8_t check_update(uint8_t i, const struct kv_packet *p)
{
    struct kv_widget w;
    uint8_t what=p->data.b[3],flags=p->data.b[10],n,was;
    uint16_t state=p->data.w[2],count=p->data.w[3],old;
    /* Phase 1. */
    n=find(i,p->data.b[2],&w);
    if (n==NONE) return KV_BAD;
    result_value=n;
    if (what & 0xe0) return KV_BAD;
    if ((what & KV_FLAGS) && (flags & 0x10)) return KV_BAD;
    if (ROWED(w.kind)) {
        if ((what & KV_COUNT) && count>0xff00u) return KV_BAD;
        if ((what & KV_STATE) && w.kind==KV_IMAGE) return KV_BAD;
    } else if ((what & KV_FORGET) ||
               ((what & KV_COUNT) && w.kind!=KV_PANEL && w.kind!=KV_SCROLLBAR)) return KV_BAD;
    if ((what & KV_FLAGS) && (flags & KV_FOCUSED) && !USED(w.kind)) return KV_BAD;
    result_value=0;
    was=w.flags;
    old=w.count;
    /* Phase 2. The frame of a list decides how many rows it has. */
    if (what & KV_FLAGS) {
        if (ROWED(w.kind)) flags=(flags & ~(KV_BORDER|KV_SMALL)) | (was & (KV_BORDER|KV_SMALL));
        w.flags=(flags & ~KV_FOCUSED) | (was & KV_FOCUSED);
    }
    if (what & KV_COUNT) w.count=count;
    if (!ROWED(w.kind)) {
        if (what & KV_STATE) {
            if (w.kind==KV_SCROLLBAR) w.text=state;
            else w.state=state;
        }
        if (what & KV_POS) w.pos=p->data.w[4];
        correct(&w);
    }
    store(i,n,&w);
    if (w.kind==KV_INPUT && !page_map(i)) {
        field_ends(window+i,records+n);
        page_unmap();
    }
    if ((was^w.flags) & KV_VISIBLE) widget_area(i,n);
    /* Phase 3. */
    if (ROWED(w.kind)) {
        if (was!=w.flags && (w.flags & KV_VISIBLE)) widget_draw(i,n);
        if (what & KV_FORGET) list_forget(i,n,0);
        else if ((what & KV_COUNT) && count!=old) list_forget(i,n,old<count ? old : count);
        if (what & KV_POS) (void)list_scroll(i,n,p->data.w[4]);
        if (what & KV_STATE) {
            if (w.kind==KV_GRID) grid_move(i,n,state,w.text,0);
            else (void)list_select(i,n,state,!(what & KV_POS));
        }
    } else if (w.kind==KV_PANEL && !(w.state & KV_GAUGE)) widget_area(i,n);
    else widget_draw(i,n);
    if ((what & KV_FLAGS) && (flags & KV_FOCUSED)) widget_focus(i,n);
    if (window[i].focus==n && !(w.flags & KV_ENABLED)) widget_focus(i,NONE);
    return KV_OK;
}

uint8_t check_text(uint8_t i, uint8_t id, uint16_t length)
{
    struct kv_widget w;
    uint8_t n=find(i,id,&w);
    char *to;
    if (n==NONE) return KV_BAD;
    result_value=n;
    if ((w.kind!=KV_LABEL && w.kind!=KV_BUTTON && w.kind!=KV_INPUT && w.kind!=KV_TOGGLE) || !w.text || length>w.count) return KV_BAD;
    result_value=0;
    if (page_map(i)) return KV_NO_ROOM;
    to=(char *)(records+window[i].records)+w.text;
    memcpy(to,block,length);
    to[length]=0;
    if (w.kind==KV_INPUT) {
        records[n].pos=length;
        records[n].state=0;
    }
    page_unmap();
    widget_draw(i,n);
    return KV_OK;
}

uint8_t check_field(uint8_t i, uint8_t id, uint16_t *length)
{
    struct kv_widget w;
    uint8_t n=find(i,id,&w);
    if (n==NONE || w.kind!=KV_INPUT || page_map(i)) return KV_BAD;
    *length=strlen((char *)(records+window[i].records)+w.text);
    memcpy(block,(char *)(records+window[i].records)+w.text,*length);
    page_unmap();
    return KV_OK;
}

uint8_t check_cursor(uint8_t i, const struct kv_packet *p)
{
    struct kv_widget w;
    uint8_t n=find(i,p->data.b[2],&w);
    if (n==NONE || w.kind!=KV_GRID || p->data.b[3]>1) return KV_BAD;
    grid_move(i,n,p->data.w[2],p->data.w[3],p->data.b[3]);
    return KV_OK;
}

uint8_t check_rows(uint8_t i, uint8_t id, uint8_t rows, uint16_t first, uint16_t length)
{
    struct kv_widget w;
    uint8_t n=find(i,id,&w);
    if (n==NONE || !ROWED(w.kind)) return KV_BAD;
    return list_rows(i,n,first,rows,length);
}

/* --- Menus ------------------------------------------------------------------ */

/** Length of a text with its zero, or zero if it is empty or too long. */
static uint8_t text_length(const uint8_t *p, const uint8_t *end, uint8_t most)
{
    uint8_t n=0;
    while (p<end && *p++) if (++n>most) return 0;
    return n && !p[-1] ? n+1 : 0;
}

uint8_t check_menus(uint8_t i, uint16_t length)
{
    const uint8_t *p=block,*end=block+length;
    uint8_t menus=0,m,k,n;
    if (length) {
        menus=*p++;
        if (menus>KV_MENUS_EACH) return KV_BAD;
        for (m=0; m<menus; ++m) {
            result_value=m;
            n=text_length(p,end,KV_MENU_TITLE_MAX);
            if (!n) return KV_BAD;
            p+=n;
            if (p==end) return KV_BAD;
            k=*p++;
            if (!k || k>KV_ITEMS_EACH) return KV_BAD;
            for (; k; --k) {
                if (end-p<2) return KV_BAD;
                p+=2;
                if (!(p[-2]|p[-1])) continue;
                if (p[-1]>=KV_COMMANDS_END>>8 || end-p<5 || p[0]>3) return KV_BAD;
                p+=3;
                n=text_length(p,end,KV_ITEM_MAX);
                if (!n) return KV_BAD;
                p+=n;
            }
        }
        if (p!=end) return KV_BAD;
        result_value=0;
        if (page_new(i)<0 || page_map(i)) return KV_NO_ROOM;
        memcpy((uint8_t *)records+PAGE_MENUS,block,length);
        page_unmap();
    }
    window[i].menus=menus;
    if (!menus && !window[i].records) page_free(i);
    if (desk.count && desk.front==i) bar_stale=2;
    return KV_OK;
}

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
