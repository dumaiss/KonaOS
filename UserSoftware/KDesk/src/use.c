/** Use of tabs, toggles, cycles and matrices. Whatever changes is drawn first
 * and reported then. */
#include "widgets.h"
#include "kos/keyboard.h"

static uint16_t now;        /* for the program */
static uint8_t reasons;     /* what it learns: bits 1<<KV_CHANGED and so on */

static void select_tab(uint8_t n)
{
    if (n>=what->count || n==what->state) return;
    ((struct kv_widget *)what)->state=now=n;
    reasons=1u<<KV_CHANGED;
    show(PART_WIDGET);
}

static void select_item(uint8_t n)
{
    if (n>=what->count || n==what->pos) return;
    ((struct kv_widget *)what)->pos=now=n;
    reasons=1u<<KV_CHANGED;
    show(PART_WIDGET);
}

/** One radio button of a group is on, and stays on. */
static void toggle(void)
{
    struct kv_widget *w=(struct kv_widget *)what;
    uint8_t group=w->state & 127,i=window_of,n=which,k;
    if (group && (w->state & KV_ON)) return;
    w->state^=KV_ON;
    now=w->state & KV_ON;
    reasons=1u<<KV_CHANGED;
    show(PART_WIDGET);
    if (!group) return;
    for (k=0; k<window[i].records; ++k)
        if (k!=n && records[k].kind==KV_TOGGLE && (uint8_t)records[k].state==(group|KV_ON)) {
            records[k].state=group;
            aim(i,k);
            show(PART_WIDGET);
        }
}

static void next_item(void)
{
    if (what->count>4) {
        popup_due=window_of+1;
        popup_widget=which;
    } else select_item(what->pos+1u<what->count ? what->pos+1 : 0);
}

static void select_cell(uint16_t n)
{
    now=n;
    if (n==what->pos) return;
    part_cell=what->pos;
    show(PART_CELL);
    ((struct kv_widget *)what)->pos=part_cell=n;
    show(PART_CELL);
    reasons|=1u<<KV_CHANGED;
}

static uint8_t matrix_key(int key)
{
    uint16_t n=what->pos;
    uint8_t col,row;
    measure_cells();
    if (n==KV_NO_ROW) {
        if (key!=KEY_LEFT && key!=KEY_RIGHT && key!=KEY_UP && key!=KEY_DOWN) return 0;
        select_cell(0);
        return 1;
    }
    col=n%cells.cols;
    row=n/cells.cols;
    switch (key) {
    case KEY_LEFT: if (col) --n; break;
    case KEY_RIGHT: if (col+1<cells.cols) ++n; break;
    case KEY_UP: if (row) n-=cells.cols; break;
    case KEY_DOWN: if (row+1<cells.rows) n+=cells.cols; break;
    case '\r': case ' ': reasons=1u<<KV_PRESSED; break;
    default: return 0;
    }
    select_cell(n);
    return 1;
}

static uint8_t begin(uint8_t i, uint8_t n)
{
    reasons=0;
    if (page_map(i)) return 0;
    aim(i,n);
    return 1;
}

static void end(uint8_t i, uint8_t id)
{
    page_unmap();
    if (reasons & 1u<<KV_CHANGED) client_note(i,KV_WIDGET,id,KV_CHANGED,now,0);
    if (reasons & 1u<<KV_PRESSED) client_note(i,KV_WIDGET,id,KV_PRESSED,now,0);
}

uint8_t use_key(uint8_t i, uint8_t n, int key)
{
    uint8_t used=0,id,back=key==KEY_LEFT || key==KEY_UP;
    uint8_t on=key==KEY_RIGHT || key==KEY_DOWN;
    if (!begin(i,n)) return 0;
    id=what->id;
    switch (what->kind) {
    case KV_TABS:
        used=key==KEY_LEFT || key==KEY_RIGHT;
        if (used) select_tab(back ? what->state-1 : what->state+1);
        break;
    case KV_TOGGLE:
        used=key==' ';
        if (used) toggle();
        break;
    case KV_CYCLE:
        used=back || on || key==' ';
        if (key==' ') next_item();
        else if (used) select_item(back ? what->pos-1 : what->pos+1);
        break;
    case KV_MATRIX: used=matrix_key(key); break;
    }
    end(i,id);
    return used;
}

void use_press(uint8_t i, uint8_t n, int x, int y)
{
    uint8_t id,k,col,row;
    const char *s;
    if (!begin(i,n)) return;
    id=what->id;
    x-=here.r.left;
    y-=here.r.top;
    switch (what->kind) {
    case KV_TABS:
        s=label(0);
        for (k=0; k<(uint8_t)what->count; ++k) {
            col=strlen(s);
            x-=6*col+14;
            if (x<0) {
                select_tab(k);
                break;
            }
            s+=col+1;
        }
        break;
    case KV_TOGGLE: toggle(); break;
    case KV_CYCLE: next_item(); break;
    case KV_MATRIX:
        measure_cells();
        if (!cells.w || !cells.h) break;
        col=(uint16_t)x/cells.w;
        row=(uint16_t)y/cells.h;
        if (col>=cells.cols || row>=cells.rows) break;
        reasons=1u<<KV_PRESSED;
        select_cell(row*(uint16_t)cells.cols+col);
        break;
    }
    end(i,id);
}

void use_item(uint8_t i, uint8_t n, uint8_t item)
{
    uint8_t id;
    if (!begin(i,n)) return;
    id=what->id;
    select_item(item);
    end(i,id);
}
