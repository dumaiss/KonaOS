/** Everything a program sends about widgets is checked here, in KView's own
 * copy, before anything changes. */
#include "widgets.h"

uint8_t block[KV_BLOCK_BYTES];
uint16_t result_value;
static struct list_state lists[LISTS];

#define DEPTH 8u /* panels inside panels */

/** Texts stand in the order of their records and do not overlap. One that
 * can change has room for its greatest length and the final zero. */
static uint8_t text_fits(const struct kv_widget *w, const uint8_t *texts, uint16_t size,
                         uint16_t *end)
{
    uint16_t at=w->text,k,most=0;
    if (w->kind!=KV_PANEL) most=w->count;
    if (!at) return !most;
    if (at<*end || at>=size || most>255) return 0;
    if (most && most+1>size-at) return 0;
    for (k=at; texts[k]; )
        if (++k==size) return 0;
    k-=at;
    if (k>(most ? most : 255)) return 0;
    *end=at+(most ? most : k)+1;
    return 1;
}

/**
 * Implementation walkthrough:
 * 1. Look at one record after the other. result_value names the one that is
 *    wrong.
 * 2. Give each list its share of the row memory. The records are in block,
 *    so their places are calculated from there.
 */
uint8_t check_widgets(uint8_t i, uint16_t length, uint8_t count)
{
    const struct kv_widget *w=(const struct kv_widget *)block,*v;
    const uint8_t *texts;
    uint16_t size,end=1,rows=PAGE_ROWS;
    uint8_t n,k,focused=0,first_choice=0,list=0;
    struct place p;
    struct list_place l;
    result_value=0;
    memset(lists,0,sizeof lists);
    if (!count) return length ? KV_BAD : KV_OK;
    if (count>KV_WIDGETS_EACH || length<count*20u) return KV_BAD;
    texts=block+count*20u;
    size=length-count*20u;
    records=(struct kv_widget *)block;
    /* Row memory is given for the largest size, so it never moves. */
    widget_root(i,window[i].flags & KV_SIZABLE);
    for (n=0; n<count; ++n,++w) {
        /* Phase 1. */
        result_value=n;
        if (w->kind>KV_PANEL+1 && !USED(w->kind)) return KV_UNSUPPORTED;
        if (w->x & 1 || w->w & 1 || w->flags & 0x10) return KV_BAD;
        if (w->x<-1024 || w->x>1024 || w->y<-1024 || w->y>1024 ||
            w->w<-1024 || w->w>1024 || w->h<-1024 || w->h>1024) return KV_BAD;
        for (k=0,v=w; v->parent!=KV_ROOT; ++k) {
            if (k==DEPTH || v->parent>=(uint8_t)(v-(struct kv_widget *)block)) return KV_BAD;
            v=(struct kv_widget *)block+v->parent;
            if (v->kind!=KV_PANEL) return KV_BAD;
        }
        if (w->id)
            for (v=(struct kv_widget *)block; v<w; ++v)
                if (v->id==w->id) return KV_BAD;
        if (w->flags & KV_FOCUSED) {
            if (focused++ || !w->id || !USED(w->kind)) return KV_BAD;
        }
        if ((w->flags & KV_DEFAULT) && (first_choice++ || w->kind!=KV_BUTTON)) return KV_BAD;
        if (w->kind!=KV_LIST) {
            if (!text_fits(w,texts,size,&end) || (w->kind==KV_INPUT && !w->count)) return KV_BAD;
            continue;
        }
        /* Phase 2. */
        if (w->text || w->count>0xff00u) return KV_BAD;
        if (list==LISTS) return KV_NO_ROOM;
        widget_place(n,&p);
        list_measure(n,&p.r,&l);
        if (!l.rows) l.rows=1;
        lists[list].at=rows;
        lists[list].rows=l.rows;
        lists[list].cols=l.cols;
        lists[list].record=n;
        rows+=l.rows*(uint16_t)(l.cols+1);
        if (rows>KV_PAGE_BYTES) return KV_NO_ROOM;
        ++list;
    }
    result_value=0;
    return KV_OK;
}

/** Caret and first character of a field after its text has changed. */
static void field_ends(const struct program_window *w, struct kv_widget *r)
{
    uint8_t n=strlen((char *)(records+w->records)+r->text);
    if (r->pos>n) r->pos=n;
    r->state&=KV_SELECTED;
}

uint8_t widgets_set(uint8_t i, uint16_t length, uint8_t count)
{
    struct program_window *w=window+i;
    struct kv_widget *r;
    uint8_t n,k,*p;
    uint16_t most;
    if (count && page_new(i)<0) return KV_NO_ROOM;
    w->records=count;
    w->focus=NONE;
    if (!count) {
        if (!w->menus) page_free(i);
        return KV_OK;
    }
    if (page_map(i)) {
        w->records=0;
        return KV_NO_ROOM;
    }
    memcpy(records,block,length);
    memcpy((uint8_t *)records+PAGE_LISTS,lists,sizeof lists);
    for (k=0; k<LISTS && lists[k].at; ++k) {
        p=(uint8_t *)records+lists[k].at;
        for (n=lists[k].rows; n; --n,p+=lists[k].cols+1) *p=MISSING;
        w->want_rows=1;
    }
    for (n=0,r=records; n<count; ++n,++r) {
        if (r->flags & KV_FOCUSED) w->focus=n;
        if (r->kind==KV_INPUT) field_ends(w,r);
        if (r->kind==KV_LIST) {
            struct place q;
            struct list_place l;
            widget_place(n,&q);
            list_measure(n,&q.r,&l);
            most=r->count>l.whole ? r->count-l.whole : 0;
            if (r->pos>most) r->pos=most;
            if (r->state>=r->count) r->state=KV_NO_ROW;
        }
    }
    page_unmap();
    return KV_OK;
}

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
    if (w.kind==KV_LIST) {
        if ((what & KV_COUNT) && count>0xff00u) return KV_BAD;
    } else if ((what & KV_FORGET) || ((what & KV_COUNT) && w.kind!=KV_PANEL)) return KV_BAD;
    if ((what & KV_FLAGS) && (flags & KV_FOCUSED) && !USED(w.kind)) return KV_BAD;
    result_value=0;
    was=w.flags;
    old=w.count;
    /* Phase 2. The frame of a list decides how many rows it has. */
    if (what & KV_FLAGS) {
        if (w.kind==KV_LIST) flags=(flags & ~(KV_BORDER|KV_SMALL)) | (was & (KV_BORDER|KV_SMALL));
        w.flags=(flags & ~KV_FOCUSED) | (was & KV_FOCUSED);
    }
    if (what & KV_COUNT) w.count=count;
    if (w.kind!=KV_LIST) {
        if (what & KV_STATE) w.state=state;
        if (what & KV_POS) w.pos=p->data.w[4];
    }
    store(i,n,&w);
    if (w.kind==KV_INPUT && !page_map(i)) {
        field_ends(window+i,records+n);
        page_unmap();
    }
    if ((was^w.flags) & KV_VISIBLE) widget_area(i,n);
    /* Phase 3. */
    if (w.kind==KV_LIST) {
        if (was!=w.flags && (w.flags & KV_VISIBLE)) widget_draw(i,n);
        if (what & KV_FORGET) list_forget(i,n,0);
        else if ((what & KV_COUNT) && count!=old) list_forget(i,n,old<count ? old : count);
        if (what & KV_POS) list_scroll(i,n,p->data.w[4]);
        if (what & KV_STATE) (void)list_select(i,n,state,!(what & KV_POS));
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
    if ((w.kind!=KV_LABEL && w.kind!=KV_BUTTON && w.kind!=KV_INPUT) || !w.text || length>w.count) return KV_BAD;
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

uint8_t check_rows(uint8_t i, uint8_t id, uint8_t rows, uint16_t first, uint16_t length)
{
    struct kv_widget w;
    uint8_t n=find(i,id,&w);
    if (n==NONE || w.kind!=KV_LIST) return KV_BAD;
    return list_rows(i,n,first,rows,length);
}
