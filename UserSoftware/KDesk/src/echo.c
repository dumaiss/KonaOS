/** Letters that a grid shows before its program knows them. The program says
 * with each KV_EDIT_LINE how many it would accept at the cursor. The keys go to
 * it as always, and its next lines correct what was shown. */
#include "widgets.h"

uint8_t echo_window,echo_record;
uint8_t echo_room;      /* letters that may still be shown */
uint8_t echo_hold;
uint8_t echo_owed;      /* the program has not answered the last one */
uint8_t echo_key;       /* its number */

void echo_stop(void)
{
    echo_room=echo_owed=0;
}

/** The row has only this many bytes while one place is drawn. */
static void cell(uint8_t *p, uint16_t line, uint8_t at, int x, int y)
{
    struct ui_rect r;
    uint8_t n=*p;
    r.left=x;
    r.right=x+char_width(lp.font);
    r.top=y;
    r.bottom=y+8;
    clip=&r;
    *p=at+2;
    grid_row(line,at);
    *p=n;
    clip=&lp.r;
}

/**
 * Implementation walkthrough:
 * 1. Only a place that nothing covers, in a line that is there.
 * 2. The row in the page gets the letter, in the colours of the one before.
 * 3. Draw the letter first. Then the rest moves to the right as a picture,
 *    except for the letter under the old cursor, which was inverted.
 */
uint8_t echo(uint8_t i, uint8_t n, int key, uint8_t room)
{
    struct kv_widget *w;
    uint8_t *p,at,length,cw;
    uint16_t line;
    int x,y;
    /* Phase 1. */
    if (!room || i!=echo_window || n!=echo_record || key<32 || key>255 || key==127 || page_map(i)) return 0;
    aim(i,n);
    w=(struct kv_widget *)what;
    line=w->text;
    p=row_at(ls,line);
    length=*p;
    at=w->state<<1;
    if (!cursor_shows() || line<w->pos || line-w->pos>=lp.whole || w->state+1>=lp.cols>>1 ||
        length==MISSING || at>length || memcmp(&here.r,&here.seen,sizeof here.r)) {
        page_unmap();
        return 0;
    }
    /* Phase 2. */
    if (length+2>ls->cols) length=ls->cols-2;
    memmove(p+at+3,p+at+1,length-at);
    p[at+1]=key;
    p[at+2]=at ? p[at] : 0;
    *p=length+2;
    /* Phase 3. */
    cw=char_width(lp.font);
    x=lp.text+w->state*cw;
    y=lp.r.top+((int)(line-w->pos)<<3);
    ++w->state;
    clip=&lp.r;
    if (at==length) grid_row(line,at);
    else {
        cell(p,line,at,x,y);
        x+=cw;
        length=(uint8_t)(length-at-2)>>1;
        if (length) copy(x,y,x+cw,y,length*cw,8);
        cell(p,line,at+2,x,y);
    }
    page_unmap();
    echo_owed=1;
    echo_key=keyed[window[i].owner-1];
    return room-1;
}
