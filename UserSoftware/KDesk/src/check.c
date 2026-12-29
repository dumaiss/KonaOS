/** Everything a program sends about widgets is checked here, in KView's own
 * copy, before anything changes. */
#include "widgets.h"

uint8_t block[KV_BLOCK_BYTES];
uint16_t result_value;
static struct list_state lists[LISTS];

#define DEPTH 8u /* panels inside panels */

/** Kinds with several texts. */
#define SEVERAL(kind) ((kind)==KV_TABS || (kind)==KV_CYCLE || (kind)==KV_MATRIX)

static uint16_t texts_of(const struct kv_widget *w)
{
    return w->kind==KV_MATRIX ? (uint8_t)w->count*(uint16_t)(w->count>>8) : w->count;
}

static uint8_t several_fit(const struct kv_widget *w, const uint8_t *texts, uint16_t size,
                           uint16_t *end)
{
    uint16_t at=w->text,n=texts_of(w);
    uint8_t k=0;
    if (!n || n>(w->kind==KV_TABS ? 16 : w->kind==KV_CYCLE ? 20 : 256) || at<*end) return 0;
    while (n) {
        if (at>=size || k>85) return 0;
        ++k;
        if (!texts[at++]) {
            --n;
            k=0;
        }
    }
    *end=at;
    return 1;
}

/** Texts stand in the order of their records and do not overlap. One that
 * can change has room for its greatest length and the final zero. */
static uint8_t text_fits(const struct kv_widget *w, const uint8_t *texts, uint16_t size,
                         uint16_t *end)
{
    uint16_t at=w->text,k,most=0;
    if (w->kind!=KV_PANEL) most=w->count;
    if (SEVERAL(w->kind)) return several_fit(w,texts,size,end);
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
        if (w->kind>KV_IMAGE) return KV_UNSUPPORTED;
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
        if (w->kind==KV_SCROLLBAR) continue;
        if (!ROWED(w->kind)) {
            if (!text_fits(w,texts,size,&end) || (w->kind==KV_INPUT && !w->count)) return KV_BAD;
            continue;
        }
        /* Phase 2. */
        if ((w->text && w->kind!=KV_GRID) || w->count>0xff00u) return KV_BAD;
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
void field_ends(const struct program_window *w, struct kv_widget *r)
{
    uint8_t n=strlen((char *)(records+w->records)+r->text);
    if (r->pos>n) r->pos=n;
    r->state=r->state & PARTLY ? 0 : r->state & KV_SELECTED;
}

/** A selection or value that does not exist becomes one that does. */
void correct(struct kv_widget *w)
{
    uint16_t n=texts_of(w);
    if (w->kind==KV_TABS && w->state>=n) w->state=0;
    if (w->kind==KV_CYCLE && w->pos>=n) w->pos=0;
    if (w->kind==KV_MATRIX && w->pos>=n) w->pos=KV_NO_ROW;
    if (w->kind==KV_LIST && w->state>=n) w->state=KV_NO_ROW;
    if (w->kind==KV_SCROLLBAR) {
        if (!(w->state & KV_SLIDER)) n=n>w->text ? n-w->text : 0;
        if (w->pos>n) w->pos=n;
    }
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
        correct(r);
        if (ROWED(r->kind)) {
            struct place q;
            struct list_place l;
            widget_place(n,&q);
            list_measure(n,&q.r,&l);
            most=r->count>l.whole ? r->count-l.whole : 0;
            if (r->pos>most) r->pos=most;
        }
    }
    page_unmap();
    return KV_OK;
}
