/** Rows of the lists: scrolling, selecting, asking for them, taking them. */
#include "widgets.h"

/** Rows that just became visible have no contents yet. */
static void forget(uint16_t first, uint16_t end)
{
    if (end>what->count) end=what->count;
    for (; first<end; ++first) *row_at(ls,first)=MISSING;
}

/**
 * The page is mapped and the list aimed.
 *
 * Implementation walkthrough:
 * 1. Keep the rows that stay visible. Every other one needs its place for
 *    a new row.
 * 2. In the front window move the picture and draw only the new rows. A row
 *    cut off at the bottom is drawn again. Behind others draw everything.
 */
static void scroll_to(int32_t to)
{
    uint16_t old=what->pos,pos,d;
    uint8_t up,most=lp.rows;
    int h;
    pos=last_top();
    if (to<0) to=0;
    if (to<pos) pos=to;
    if (pos==old) return;
    ((struct kv_widget *)what)->pos=pos;
    window[window_of].want_rows=1;
    work|=WORK_EVENTS;
    /* Phase 1. */
    up=pos>old;
    d=up ? pos-old : old-pos;
    if (d>=ls->rows) forget(pos,pos+ls->rows);
    else if (up) forget(old+ls->rows,pos+ls->rows);
    else forget(pos,old);
    /* Phase 2. */
    h=lp.r.bottom-lp.r.top;
    if (d<lp.whole && in_front() && here.seen.bottom==here.r.bottom &&
        here.seen.top==here.r.top && here.seen.left<=lp.r.left && here.seen.right>=lp.r.right) {
        int by=(int)d*lp.height;
        clip=&lp.r;
        if (up) {
            copy(lp.r.left,lp.r.top+by,lp.r.left,lp.r.top,lp.r.right-lp.r.left,h-by);
            show_rows(lp.whole-(uint8_t)d,most,0);
        } else {
            copy(lp.r.left,lp.r.top,lp.r.left,lp.r.top+by,lp.r.right-lp.r.left,h-by);
            show_rows(0,d,0);
        }
    } else show_rows(0,most,0);
    show(PART_BAR);
}

static uint8_t aim_list(uint8_t i, uint8_t n)
{
    if (page_map(i)) return 0;
    aim(i,n);
    return 1;
}

void list_scroll(uint8_t i, uint8_t n, int32_t pos)
{
    if (!aim_list(i,n)) return;
    scroll_to(pos);
    page_unmap();
}

uint8_t list_select(uint8_t i, uint8_t n, uint16_t row, uint8_t show_it)
{
    uint16_t old;
    if (!aim_list(i,n)) return 0;
    old=what->state;
    if (row>=what->count) row=KV_NO_ROW;
    ((struct kv_widget *)what)->state=row;
    if (old!=row) {
        if (old<what->count) show_row(old,0);
        if (row<what->count) show_row(row,0);
    }
    if (show_it && row!=KV_NO_ROW) {
        if (row<what->pos) scroll_to(row);
        else if (row>=what->pos+lp.whole) scroll_to((int32_t)row-lp.whole+1);
    }
    page_unmap();
    return old!=row;
}

/** The rows from this one on have new contents, or are new. */
void list_forget(uint8_t i, uint8_t n, uint16_t from)
{
    struct kv_widget *w;
    if (!aim_list(i,n)) return;
    w=(struct kv_widget *)what;
    if (w->pos>last_top()) {
        w->pos=last_top();
        from=0;
    }
    if (from<w->pos) from=w->pos;
    if (w->state>=w->count) w->state=KV_NO_ROW;
    ls->asked_rows=0;
    forget(from,w->pos+ls->rows);
    window[i].want_rows=1;
    show_rows(0,lp.rows,0);
    show(PART_BAR);
    page_unmap();
}

void list_resized(uint8_t i)
{
    uint8_t k;
    uint16_t old;
    if (!window[i].records || page_map(i)) return;
    for (k=0; k<LISTS; ++k) {
        if (!LIST(k)->at) continue;
        aim(i,LIST(k)->record);
        old=what->pos;
        if (old<=last_top()) continue;
        ((struct kv_widget *)what)->pos=last_top();
        forget(what->pos,old-what->pos<ls->rows ? old : what->pos+ls->rows);
        window[i].want_rows=1;
    }
    page_unmap();
}

/** Return one if the row is part of the list and may be visible. */
static uint8_t kept(uint16_t row)
{
    return row>=what->pos && row<what->count && row-what->pos<ls->rows;
}

/**
 * Implementation walkthrough:
 * 1. Walk through all rows once before anything changes.
 * 2. Take those that are still visible. Draw each from its first new
 *    character. Rows that came too late are ignored.
 * 3. What has arrived in order need not arrive again.
 */
uint8_t list_rows(uint8_t i, uint8_t n, uint16_t first, uint8_t rows, uint16_t length)
{
    const uint8_t *p=block;
    uint8_t k,*to,d,m;
    uint16_t at=0;
    /* Phase 1. */
    for (k=0; k<rows; ++k) {
        if (at>=length || block[at]>128) return KV_BAD;
        at+=block[at]+1;
    }
    if (at!=length) return KV_BAD;
    if (!aim_list(i,n)) return KV_NO_ROOM;
    /* Phase 2. */
    for (k=0; k<rows; ++k,p+=*p+1) {
        if (!kept(first+k)) continue;
        to=row_at(ls,first+k);
        m=*p<ls->cols ? *p : ls->cols;
        d=0;
        if (*to!=MISSING) {
            while (d<m && d<*to && to[d+1]==p[d+1]) ++d;
            if (d==m && m==*to) continue;
        }
        *to=m;
        memcpy(to+1,p+1,m);
        show_row(first+k,d);
    }
    /* Phase 3. */
    if (ls->asked_rows) {
        uint16_t end=first+rows,last_row=ls->asked+ls->asked_rows;
        if (first<=ls->asked && end>ls->asked) {
            ls->asked_rows=end<last_row ? last_row-end : 0;
            ls->asked=end;
        } else if (first<last_row && end>ls->asked) ls->asked_rows=0;
    }
    window[i].want_rows=1;
    page_unmap();
    return KV_OK;
}

static uint8_t need_list,need_rows,need_window;
static uint16_t need_first;

/** One range for each list, from its first missing row to its last. */
uint8_t list_need(uint8_t i, uint8_t *id, uint16_t *first)
{
    uint8_t k,j,from,to;
    if (page_map(i)) return 0;
    need_rows=0;
    for (k=0; k<LISTS && !need_rows; ++k) {
        const struct list_state *s=LIST(k);
        if (!s->at) continue;
        aim(i,s->record);
        from=NONE;
        to=0;
        for (j=0; j<ls->rows && kept(what->pos+j); ++j)
            if (*row_at(ls,what->pos+j)==MISSING) {
                if (from==NONE) from=j;
                to=j+1;
            }
        if (from==NONE) continue;
        need_first=what->pos+from;
        if (ls->asked_rows && need_first>=ls->asked &&
            what->pos+to<=ls->asked+ls->asked_rows) continue;
        need_list=k;
        need_window=i;
        need_rows=to-from;
        *id=what->id;
        *first=need_first;
    }
    page_unmap();
    return need_rows;
}

void list_asked(void)
{
    if (page_map(need_window)) return;
    LIST(need_list)->asked=need_first;
    LIST(need_list)->asked_rows=need_rows;
    page_unmap();
}

/* --- Under the pointer ----------------------------------------------------- */

void list_hit(uint8_t i, uint8_t n, int x, int y, struct list_hit *h)
{
    memset(h,0,sizeof *h);
    if (!aim_list(i,n)) return;
    h->whole=lp.whole;
    h->pos=what->pos;
    h->count=what->count;
    h->selected=what->state;
    if (x>=here.r.right-10) {
        measure_track(what->pos);
        if (track.size) {
            if (y<track.top) h->part=LIST_UP;
            else if (y>=track.bottom) h->part=LIST_DOWN;
            else if (y<track.thumb) h->part=LIST_ABOVE;
            else if (y>=track.thumb+track.size) h->part=LIST_BELOW;
            else h->part=LIST_THUMB;
            h->grab=y-track.thumb;
        }
    } else if (y>=lp.r.top && y<lp.r.bottom) {
        h->row=what->pos+(uint16_t)(y-lp.r.top)/lp.height;
        if (h->row<what->count) h->part=LIST_ROW;
    }
    page_unmap();
}

uint16_t list_drag(uint8_t i, uint8_t n, int top)
{
    uint16_t room,was=0;
    if (!aim_list(i,n)) return 0;
    measure_track(what->pos);
    if (track.size) {
        room=track.bottom-track.top-track.size;
        top-=track.top;
        if (top<0) top=0;
        if ((uint16_t)top>room) top=room;
        was=drag_pos;
        drag_pos=room ? scale(top,track.most,room) : 0;
        dragging=1;
        if (was!=drag_pos) show(PART_BAR);
        dragging=0;
        was=drag_pos;
    }
    page_unmap();
    return was;
}
