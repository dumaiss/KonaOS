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
static uint8_t scroll_to(int32_t to)
{
    uint16_t old=what->pos,pos,d;
    uint8_t up,most=lp.rows;
    int h;
    pos=last_top();
    if (to<0) to=0;
    if (to<pos) pos=to;
    if (pos==old) return 0;
    ((struct kv_widget *)what)->pos=pos;
    if (what->kind==KV_SCROLLBAR) {
        show(PART_BAR);
        return 1;
    }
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
    return 1;
}

static uint8_t aim_list(uint8_t i, uint8_t n)
{
    if (page_map(i)) return 0;
    aim(i,n);
    return 1;
}

uint8_t list_scroll(uint8_t i, uint8_t n, int32_t pos)
{
    uint8_t changed;
    if (!aim_list(i,n)) return 0;
    changed=scroll_to(pos);
    page_unmap();
    return changed;
}

/** Scroll until the row is visible. */
static void reveal(uint16_t row)
{
    if (row<what->pos) (void)scroll_to(row);
    else if (row>=what->pos+lp.whole) (void)scroll_to((int32_t)row-lp.whole+1);
}

/** The old place is inverted back, then the new one inverted. */
void grid_move(uint8_t i, uint8_t n, uint16_t column, uint16_t line, uint8_t show_it)
{
    struct kv_widget *w;
    if (!aim_list(i,n)) return;
    w=(struct kv_widget *)what;
    if (w->state!=column || w->text!=line) {
        if (cursor_shows()) show(PART_CURSOR);
        w->state=column;
        w->text=line;
        if (cursor_shows()) show(PART_CURSOR);
    }
    if (show_it) reveal(line);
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
    if (show_it && row!=KV_NO_ROW) reveal(row);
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
    if (w->kind==KV_LIST && w->state>=w->count) w->state=KV_NO_ROW;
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

/** Bytes of a row that starts with this number. */
static uint8_t row_bytes(uint8_t n)
{
    return what->kind==KV_GRID ? n<<1 : n;
}

/**
 * Implementation walkthrough:
 * 1. Walk through all rows once before anything changes.
 * 2. Take those that are still visible. Draw each from its first new
 *    character. Rows that came too late are ignored. A picture is drawn
 *    once for all of them.
 * 3. What has arrived in order need not arrive again.
 */
uint8_t list_rows(uint8_t i, uint8_t n, uint16_t first, uint8_t rows, uint16_t length)
{
    const uint8_t *p=block;
    uint8_t k,*to,d,m,most,from=NONE,end_row=0;
    uint16_t at=0;
    if (!aim_list(i,n)) return KV_NO_ROOM;
    /* Phase 1. */
    most=what->kind==KV_IMAGE ? 254 : what->kind==KV_GRID ? 127 : 128;
    for (k=0; k<rows; ++k) {
        if (at>=length || block[at]>most) break;
        at+=row_bytes(block[at])+1;
    }
    if (k<rows || at!=length) {
        page_unmap();
        return KV_BAD;
    }
    /* Phase 2. */
    for (k=0; k<rows; ++k,p+=row_bytes(*p)+1) {
        if (!kept(first+k)) continue;
        /* This line has letters that the program does not know yet. */
        if (echo_owed && first+k==what->text && i==echo_window && n==echo_record) continue;
        to=row_at(ls,first+k);
        m=row_bytes(*p);
        if (m>ls->cols) m=ls->cols;
        d=0;
        if (*to!=MISSING) {
            while (d<m && d<*to && to[d+1]==p[d+1]) ++d;
            if (d==m && m==*to) continue;
        }
        *to=m;
        memcpy(to+1,p+1,m);
        if (what->kind==KV_IMAGE) {
            end_row=first+k-what->pos;
            if (from==NONE) from=end_row;
            ++end_row;
        } else show_row(first+k,what->kind==KV_GRID ? d & ~1 : d);
    }
    if (from!=NONE) show_rows(from,end_row,0);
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

uint8_t list_waits(uint8_t i)
{
    uint8_t n=window[i].focus,waits=0;
    if (n==NONE || !window[i].records || !aim_list(i,n)) return 0;
    if (what->kind==KV_LIST) waits=window[i].want_rows || ls->asked_rows ? 2 : 1;
    page_unmap();
    return waits;
}

/* --- Under the pointer ----------------------------------------------------- */

static void nearest(int x, int y, struct list_hit *h)
{
    uint8_t most=lp.cols>>1;
    x-=lp.text;
    if (x<0) x=0;
    h->column=(uint16_t)x/char_width(lp.font);
    if (h->column>most) h->column=most;
    h->row=what->pos;
    if (y<lp.r.top) {
        if (h->row) --h->row;
    } else {
        most=y<lp.r.bottom ? (uint16_t)(y-lp.r.top)>>3 : lp.whole;
        h->row+=most;
    }
    if (h->row>=what->count) h->row=what->count ? what->count-1 : 0;
    h->part=LIST_CELLS;
}

void grid_hit(uint8_t i, uint8_t n, int x, int y, struct list_hit *h)
{
    if (!aim_list(i,n)) return;
    nearest(x,y,h);
    page_unmap();
}

void list_hit(uint8_t i, uint8_t n, int x, int y, struct list_hit *h)
{
    memset(h,0,sizeof *h);
    if (!aim_list(i,n)) return;
    h->whole=lp.whole;
    h->pos=what->pos;
    h->count=what->count;
    h->selected=what->state;
    if (what->kind==KV_SCROLLBAR) {
        h->whole=what->state & KV_SLIDER ? what->count>>3 : what->text;
        if (!h->whole) h->whole=1;
    }
    if (what->kind==KV_SCROLLBAR || x>=here.r.right-10) {
        measure_track(what->pos);
        if (across()) y=x;
        if (track.size) {
            if (y<track.top) h->part=LIST_UP;
            else if (y>=track.bottom) h->part=LIST_DOWN;
            else if (y<track.thumb) h->part=LIST_ABOVE;
            else if (y>=track.thumb+track.size) h->part=LIST_BELOW;
            else h->part=LIST_THUMB;
            h->grab=y-track.thumb;
        }
    } else if (what->kind==KV_GRID) nearest(x,y,h);
    else if (y>=lp.r.top && y<lp.r.bottom) {
        h->row=what->pos+(uint16_t)(y-lp.r.top)/lp.height;
        if (h->row<what->count) h->part=LIST_ROW;
    }
    page_unmap();
}

uint16_t list_drag(uint8_t i, uint8_t n, int x, int y, int grab)
{
    int top;
    uint16_t room,was=0;
    if (!aim_list(i,n)) return 0;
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
