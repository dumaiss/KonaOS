/** Where a widget is, and which one is meant. Resident, because looks and
 * lists both need it for every widget. */
#include "widgets.h"

static struct place root,parent;
static uint8_t parent_of; /* record whose place is in parent */

const struct ui_rect desktop={0,UI_BAR_HEIGHT,UI_WIDTH,UI_HEIGHT};

/** A maximized window has neither frame nor title. */
void window_inside(uint8_t i, uint8_t largest, struct ui_rect *r)
{
    if (largest || desk.slot[i].full) {
        *r=desktop;
        return;
    }
    *r=desk.slot[i].bounds;
    if (window[i].flags & KV_DIALOG) {
        r->left+=4;
        r->top+=TITLE_HEIGHT+1;
        r->right-=4;
        r->bottom-=2;
        return;
    }
    r->left+=2;
    r->top+=TITLE_HEIGHT;
    r->right-=2;
    --r->bottom;
}

void widget_root(uint8_t i, uint8_t largest)
{
    window_inside(i,largest,&root.r);
    root.seen=root.r;
    parent_of=KV_ROOT;
    parent=root;
}

/** Numbers below zero, and sizes up to zero, count from the far edge. */
void widget_place(uint8_t n, struct place *p)
{
    const struct kv_widget *w=records+n;
    if (w->parent==KV_ROOT) *p=root;
    else {
        if (w->parent!=parent_of) {
            struct place q;
            widget_place(w->parent,&q);
            parent=q;
            parent_of=w->parent;
        }
        *p=parent;
    }
    {
        int left=(w->x<0 ? p->r.right : p->r.left)+w->x;
        int top=(w->y<0 ? p->r.bottom : p->r.top)+w->y;
        p->r.right=(w->w<=0 ? p->r.right : left)+w->w;
        p->r.bottom=(w->h<=0 ? p->r.bottom : top)+w->h;
        p->r.left=left;
        p->r.top=top;
    }
    (void)ui_intersect(&p->seen,&p->seen,&p->r);
    if (!(w->flags & KV_VISIBLE)) p->seen.right=p->seen.left;
}

uint16_t scale(uint16_t a, uint16_t b, uint16_t c)
{
    uint32_t sum=0,x=a;
    for (; b; b>>=1,x<<=1)
        if (b & 1) sum+=x;
    return sum/c;
}

struct list_state *list_of(uint8_t n)
{
    struct list_state *s=LIST(0);
    while (!s->at || s->record!=n) ++s;
    return s;
}

uint8_t *row_at(const struct list_state *s, uint16_t row)
{
    return (uint8_t *)records+s->at+(uint8_t)(row%s->rows)*(uint16_t)(s->cols+1);
}

/** The scrollbar takes ten pixels, its right line is the frame. A picture has
 * none. */
void list_measure(uint8_t n, const struct ui_rect *r, struct list_place *l)
{
    const struct kv_widget *w=records+n;
    uint8_t border=(w->flags & KV_BORDER)!=0;
    int rows,cols;
    l->font=w->flags & KV_SMALL ? GFX_FONT_4X6 : GFX_FONT_6X8;
    l->height=w->flags & KV_SMALL || w->kind==KV_GRID ? 8 : 10;
    l->r.left=r->left+(border<<1);
    l->r.top=r->top+border;
    l->r.right=r->right-10;
    l->r.bottom=r->bottom-border;
    l->text=l->r.left+2;
    if (w->kind==KV_IMAGE) {
        l->height=1;
        l->text=l->r.left;
        l->r.right=r->right-(border<<1);
    }
    rows=l->r.bottom-l->r.top;
    cols=l->r.right-l->text;
    if (rows<0) rows=0;
    if (cols<0) cols=0;
    if (l->height==8) {
        /* Without a division, for the sake of typing. */
        l->whole=(uint16_t)rows>>3;
        l->rows=(uint16_t)(rows+7)>>3;
    } else {
        l->whole=rows/l->height;
        l->rows=(rows+l->height-1)/l->height;
    }
    if (w->kind==KV_IMAGE) {
        cols>>=w->state & KV_DEEP ? 1 : 2;
        l->cols=cols>254 ? 254 : cols;
    }
    else l->cols=(uint16_t)cols/char_width(l->font);
    if (w->kind==KV_GRID) l->cols<<=1; /* bytes, a character and its colours */
}

struct place here;            /* of the widget being drawn */
const struct kv_widget *what;
uint8_t which,window_of;      /* record and window being drawn */

struct list_place lp;
struct list_state *ls;
uint8_t dragging;
uint16_t drag_pos;

uint8_t in_front(void)
{
    return desk.count && desk.front==window_of;
}

struct track track;

uint8_t across(void)
{
    return what->kind==KV_SCROLLBAR && ((what->state & KV_SLIDER) ||
                                        here.r.right-here.r.left>here.r.bottom-here.r.top);
}

static uint16_t page(void)
{
    if (what->kind!=KV_SCROLLBAR) return lp.whole;
    return what->state & KV_SLIDER ? 0 : what->text;
}

uint16_t last_top(void)
{
    uint16_t n=page();
    return what->count>n ? what->count-n : 0;
}

void measure_track(uint16_t pos)
{
    uint16_t room;
    uint8_t wide=across(),least=wide ? 12 : 6;
    track.top=here.r.top+10;
    track.bottom=here.r.bottom-10;
    if (wide) {
        room=what->state & KV_SLIDER ? 2 : 14;
        track.top=here.r.left+room;
        track.bottom=here.r.right-room;
    }
    track.most=last_top();
    track.size=0;
    if (!track.most || track.bottom-track.top<(least<<1)) return;
    room=track.bottom-track.top;
    track.size=scale(room,page(),what->count) & ~1;
    if (track.size<least) track.size=least;
    track.thumb=scale(room-track.size,pos,track.most);
    if (wide) track.thumb&=~1;
    track.thumb+=track.top;
}

const char *label(uint8_t n)
{
    const char *s=(const char *)(records+window[window_of].records)+what->text;
    for (; n; --n) while (*s++) ;
    return s;
}

/** Get ready for one widget of the mapped page. */
void aim(uint8_t i, uint8_t n)
{
    window_of=i;
    which=n;
    what=records+n;
    widget_place(n,&here);
    if (ROWED(what->kind)) {
        ls=list_of(n);
        list_measure(n,&here.r,&lp);
        if (lp.rows>ls->rows) lp.rows=ls->rows;
    }
}

