/** Looks of the widgets, and changes on the screen. A widget is a few filled
 * rectangles, a text, and an inversion if it is pressed or selected. */
#include "widgets.h"

uint8_t pressed_window,pressed;
/* --- Looks ----------------------------------------------------------------- */

uint8_t ink(uint8_t colour)
{
    return what->flags & KV_ENABLED ? colour : UI_DARK;
}

static const char *text_of(uint8_t *length)
{
    const char *s;
    if (!what->text) {
        *length=0;
        return "";
    }
    s=(const char *)(records+window[window_of].records)+what->text;
    *length=strlen(s);
    return s;
}

/** Text and ground colour. Zero means black on white. */
static uint8_t colours(uint8_t *ground)
{
    uint8_t c=what->state>>8;
    if (!c) c=0x03;
    *ground=c & 15;
    return c>>4;
}

static void draw_panel(void)
{
    uint8_t n,ground,fg=colours(&ground);
    const char *s=text_of(&n);
    int x=here.r.left,y=here.r.top,w=here.r.right-x,h=here.r.bottom-y;
    int done=0;
    if (n) { y+=4; h-=4; }
    /* A gauge changes often. Nothing in it is painted twice, or it flickers. */
    if ((what->state & KV_GAUGE) && what->count) {
        uint16_t pos=what->pos>what->count ? what->count : what->pos;
        done=scale(w-4,pos,what->count) & ~1;
        fill(x+2,y+1,done,h-2,UI_DARK);
        fill(x,y,2,h,ground);
        fill(x+2,y,done,1,ground);
        fill(x+2,y+h-1,done,1,ground);
        done+=2;
    }
    fill(x+done,y,w-done,h,ground);
    if (what->flags & KV_BORDER) frame(x,y,w,h,1,ink(fg));
    if (n) {
        fill(x+10,y-4,6*n+4,8,ground);
        text(x+12,y-4,s,n,ink(fg),ground,GFX_FONT_6X8);
    }
}

static void draw_label(void)
{
    uint8_t n,ground,fg=colours(&ground),align=what->state & 3,edge=0;
    uint8_t font=what->flags & KV_SMALL ? GFX_FONT_4X6 : GFX_FONT_6X8;
    uint8_t cw=char_width(font);
    const char *s=text_of(&n);
    int x=here.r.left,y=here.r.top,w=here.r.right-x,h=here.r.bottom-y,room;
    fill(x,y,w,h,ground);
    if (what->flags & KV_ACCENT) fg=4;
    if (what->flags & KV_BORDER) {
        frame(x,y,w,h,1,ink(fg));
        edge=4;
    }
    room=w-2*edge;
    if (room<cw) return;
    if (n*cw>room) n=(uint16_t)room/cw;
    room-=n*cw;
    x+=edge;
    if (align==KV_CENTRE) x+=(room>>1) & ~1;
    else if (align==KV_ALIGN_RIGHT) x+=room & ~1;
    text(x,y+(h-(font==GFX_FONT_4X6 ? 6 : 8))/2,s,n,ink(fg),ground,font);
}

static void draw_button(void)
{
    uint8_t n,small=what->flags & KV_SMALL,cw=small ? 4 : 6;
    const char *s=text_of(&n);
    int x=here.r.left,y=here.r.top,w=here.r.right-x,h=here.r.bottom-y,at;
    fill(x,y,w,h,UI_WHITE);
    frame(x,y,w,h,what->flags & KV_DEFAULT ? 2 : 1,ink(UI_BLACK));
    if (n*cw>w-8) n=w>8 ? (uint16_t)(w-8)/cw : 0;
    at=x+(((w-n*cw)>>1) & ~1);
    y+=(h-(small ? 6 : 8))>>1;
    text(at,y,s,n,ink(UI_BLACK),UI_WHITE,small ? GFX_FONT_4X6 : GFX_FONT_6X8);
    if (window[window_of].focus==which) fill(at,y+(small ? 7 : 8),n*cw,1,UI_BLACK);
    if (pressed_window==window_of && pressed==which)
        invert(x,here.r.top,w,h);
}

/* --- Lists ----------------------------------------------------------------- */

/** Draw a row from this character on, over its whole height. */
static void draw_row(uint16_t row, uint8_t from)
{
    int y,x=lp.r.left;
    uint8_t fg=ink(UI_BLACK),bg=UI_WHITE,n=0;
    const uint8_t *p=0;
    if (what->kind==KV_GRID) {
        grid_row(row,from);
        return;
    }
    y=lp.r.top+(int)(row-what->pos)*lp.height;
    if (row<what->count) {
        p=row_at(ls,row);
        n=*p++;
        if (row==what->state) {
            if (window[window_of].focus==which && in_front() && (what->flags & KV_ENABLED)) {
                fg=UI_WHITE;
                bg=UI_BLACK;
            } else bg=UI_LIGHT;
        }
        if (n==MISSING) {
            n=0;
            if (bg==UI_WHITE) bg=UI_LIGHT;
        }
    }
    if (from) x=lp.text+from*char_width(lp.font);
    fill(x,y,lp.r.right-x,lp.height,bg);
    if (n>from)
        text(lp.text+from*char_width(lp.font),y+1,(const char *)p+from,n-from,fg,bg,lp.font);
}

static void draw_bar(void)
{
    static const char arrows[2]={0x1e,0x1f};
    int x=here.r.right-10,y=here.r.top,h=here.r.bottom-y;
    uint8_t fg;
    if (what->kind==KV_IMAGE) return;
    if (across()) {
        looks();
        return;
    }
    fill(x,y,2,h,UI_BLACK);
    fill(x+8,y,2,h,UI_BLACK);
    if ((what->flags & KV_BORDER) || what->kind==KV_SCROLLBAR) {
        fill(x,y,10,1,UI_BLACK);
        fill(x,y+h-1,10,1,UI_BLACK);
        ++y;
        h-=2;
    }
    if (!in_front() || h<20) {
        fill(x+2,y,6,h,UI_WHITE);
        return;
    }
    measure_track(dragging ? drag_pos : what->pos);
    fg=track.size ? UI_BLACK : UI_DARK;
    text(x+2,y,arrows,1,fg,UI_WHITE,GFX_FONT_6X8);
    text(x+2,y+h-8,arrows+1,1,fg,UI_WHITE,GFX_FONT_6X8);
    y=here.r.top+9;
    fill(x+2,y,6,1,UI_BLACK);
    fill(x+2,here.r.bottom-10,6,1,UI_BLACK);
    if (!track.size) {
        fill(x+2,track.top,6,track.bottom-track.top,UI_LIGHT);
        return;
    }
    fill(x+2,track.top,6,track.thumb-track.top,UI_LIGHT);
    fill(x+2,track.thumb,6,track.size,UI_WHITE);
    h=track.thumb+track.size;
    fill(x+2,h,6,track.bottom-h,UI_LIGHT);
    if (track.thumb>track.top) fill(x+2,track.thumb-1,6,1,UI_BLACK);
    if (h<track.bottom) fill(x+2,h,6,1,UI_BLACK);
}

/** Rows first to last on the screen, counted from the top of the list. */
static void draw_rows(uint8_t first, uint8_t end, uint8_t from)
{
    const struct ui_rect *all=clip;
    struct ui_rect inside;
    if (end>lp.rows) end=lp.rows;
    if (ui_intersect(&inside,all,&lp.r)) {
        clip=&inside;
        if (what->kind==KV_IMAGE) {
            /* All of them at once, as far as they lie inside. */
            if (inside.top<lp.r.top+first) inside.top=lp.r.top+first;
            if (inside.bottom>lp.r.top+end) inside.bottom=lp.r.top+end;
            if (inside.top<inside.bottom) image_rows();
        } else for (; first<end; ++first) {
            int y=lp.r.top+first*lp.height;
            if (y+lp.height>inside.top && y<inside.bottom) draw_row(what->pos+first,from);
        }
    }
    clip=all;
}

static void draw_list(void)
{
    int x=here.r.left,y=here.r.top,w=here.r.right-x;
    if (what->flags & KV_BORDER) {
        fill(x,y,w,1,UI_BLACK);
        fill(x,here.r.bottom-1,w,1,UI_BLACK);
        fill(x,y,2,here.r.bottom-y,UI_BLACK);
        if (what->kind==KV_IMAGE) fill(here.r.right-2,y,2,here.r.bottom-y,UI_BLACK);
    }
    draw_rows(0,lp.rows,0);
    draw_bar();
}

static void look(void)
{
    switch (what->kind) {
    case KV_PANEL: draw_panel(); break;
    case KV_LABEL: draw_label(); break;
    case KV_BUTTON: draw_button(); break;
    case KV_LIST: case KV_GRID: case KV_IMAGE: draw_list(); break;
    case KV_SCROLLBAR: draw_bar(); break;
    case KV_INPUT: more_look(); break;
    default: looks();
    }
}

void widget_all(uint8_t i)
{
    const struct ui_rect *all=clip;
    struct ui_rect part;
    uint8_t n;
    for (n=0; n<window[i].records; ++n) {
        aim(i,n);
        if (empty(&here.seen) || !ui_intersect(&part,all,&here.seen)) continue;
        clip=&part;
        look();
    }
    clip=all;
}

/* --- Changes on the screen ------------------------------------------------- */

static uint8_t part_kind,part_first,part_end,part_from;
uint16_t part_cell;

/** Draw the chosen part where no other window covers it. */
static void visible(uint8_t above, const struct ui_rect *r)
{
    struct ui_rect parts[4];
    uint8_t n;
    if (above<desk.count) {
        n=exposed(parts,r,&desk.slot[desk.order[above]].bounds);
        while (n) visible(above+1,&parts[--n]);
        return;
    }
    clip=r;
    switch (part_kind) {
    case PART_WIDGET: look(); break;
    case PART_AREA:
        fill(r->left,r->top,r->right-r->left,r->bottom-r->top,UI_WHITE);
        n=which;
        widget_all(window_of);
        aim(window_of,n);
        break;
    case PART_ROWS: draw_rows(part_first,part_end,part_from); break;
    case PART_BAR: draw_bar(); break;
    case PART_CURSOR: grid_cursor(); break;
    case PART_CELL: invert_cell(part_cell); break;
    case PART_PRESS:
        invert(here.r.left,here.r.top,here.r.right-here.r.left,here.r.bottom-here.r.top);
        break;
    }
}

/** The widget is aimed and its page mapped. */
void show(uint8_t kind)
{
    uint8_t k;
    struct ui_rect r;
    if (!desk.slot[window_of].open || empty(&here.seen)) return;
    for (k=0; desk.order[k]!=window_of; ++k) ;
    part_kind=kind;
    r=here.seen;
    visible(k+1,&r);
}

void show_rows(uint8_t first, uint8_t end, uint8_t from)
{
    part_first=first;
    part_end=end;
    part_from=from;
    show(PART_ROWS);
}

/** One row of the data, if it is on the screen. */
void show_row(uint16_t row, uint8_t from)
{
    uint16_t k=row-what->pos;
    if (row>=what->pos && k<lp.rows) show_rows(k,k+1,from);
}

void widget_draw(uint8_t i, uint8_t n)
{
    if (page_map(i)) return;
    aim(i,n);
    show(PART_WIDGET);
    page_unmap();
}

void widget_area(uint8_t i, uint8_t n)
{
    uint8_t hidden;
    if (page_map(i)) return;
    /* A widget that has just disappeared leaves its place behind. */
    hidden=!(records[n].flags & KV_VISIBLE);
    records[n].flags|=KV_VISIBLE;
    aim(i,n);
    if (hidden) records[n].flags&=~KV_VISIBLE;
    show(PART_AREA);
    page_unmap();
}

/** Scrollbars and the selected row differ between front and rear. */
void widget_active(uint8_t i)
{
    uint8_t n;
    if (!window[i].records || page_map(i)) return;
    for (n=0; n<window[i].records; ++n) {
        aim(i,n);
        if (what->kind==KV_INPUT && window[i].focus==n) show(PART_WIDGET);
        if (what->kind==KV_SCROLLBAR) show(PART_BAR);
        if (!ROWED(what->kind)) continue;
        show(PART_BAR);
        if (window[i].focus==n && mark()<what->count) show_row(mark(),0);
    }
    page_unmap();
}

/** Only these react. A widget without a number never does. */
static uint8_t usable(void)
{
    return what->id && USED(what->kind) &&
           (what->flags & KV_ENABLED) && !empty(&here.seen);
}

uint8_t widget_hit(uint8_t i, int x, int y)
{
    uint8_t n,found=NONE;
    if (!window[i].records || page_map(i)) return NONE;
    for (n=window[i].records; n-- && found==NONE; ) {
        aim(i,n);
        if (x>=here.seen.left && x<here.seen.right &&
            y>=here.seen.top && y<here.seen.bottom && usable()) found=n;
    }
    page_unmap();
    return found;
}

/** The part of the look that depends on the focus. */
static void refocus(uint8_t i, uint8_t n)
{
    if (n==NONE) return;
    aim(i,n);
    if (ROWED(what->kind)) {
        if (mark()<what->count) show_row(mark(),0);
    } else show(PART_WIDGET);
}

void widget_focus(uint8_t i, uint8_t n)
{
    uint8_t old=window[i].focus;
    if (old==n || page_map(i)) return;
    if (old!=NONE) records[old].flags&=~KV_FOCUSED;
    if (n!=NONE) records[n].flags|=KV_FOCUSED;
    window[i].focus=n;
    refocus(i,old);
    if (old!=NONE && what->kind==KV_INPUT)
        client_note(i,KV_WIDGET,what->id,KV_LEFT,0,0);
    refocus(i,n);
    page_unmap();
}

uint8_t widget_next(uint8_t i, uint8_t n)
{
    uint8_t left=window[i].records;
    if (!left || page_map(i)) return n;
    for (; left; --left) {
        if (++n>=window[i].records) n=0;
        aim(i,n);
        /* A scrollbar is for the mouse, but a slider is not. */
        if (usable() && (what->kind!=KV_SCROLLBAR || (what->state & KV_SLIDER))) break;
    }
    page_unmap();
    return left ? n : NONE;
}

uint8_t widget_default(uint8_t i)
{
    uint8_t n,found=NONE;
    if (!window[i].records || page_map(i)) return NONE;
    for (n=0; n<window[i].records; ++n) {
        aim(i,n);
        if (what->kind==KV_BUTTON && (what->flags & KV_DEFAULT) && usable()) found=n;
    }
    page_unmap();
    return found;
}

void widget_press(uint8_t i, uint8_t n, uint8_t down)
{
    uint8_t is=pressed_window==i && pressed==n;
    if (is==down) return;
    pressed_window=down ? i : NONE;
    pressed=n;
    if (page_map(i)) return;
    aim(i,n);
    show(PART_PRESS);
    page_unmap();
}

