/** Looks of bars that lie across, matrices, grids and pictures. Resident,
 * because they do not fit in the overlay of the others. */
#include "widgets.h"

static uint8_t focused(void)
{
    return window[window_of].focus==which;
}

/* --- SCROLLBAR, across ------------------------------------------------------ */

void draw_across(void)
{
    static const char arrows[2]={0x11,0x10};
    int x=here.r.left,y=here.r.top,w=here.r.right-x,h=here.r.bottom-y,end;
    uint8_t slider=what->state & KV_SLIDER,fg;
    if (!in_front() && !slider) {
        frame(x,y,w,h,1,UI_BLACK);
        fill(x+2,y+1,w-4,h-2,UI_WHITE);
        return;
    }
    frame(x,y,w,h,1,ink(UI_BLACK));
    measure_track(dragging ? drag_pos : what->pos);
    ++y;
    h-=2;
    if (!slider) {
        fg=track.size ? UI_BLACK : UI_DARK;
        for (end=x+2; ; end=x+w-12) {
            fill(end,y,10,h,UI_WHITE);
            text(end+2,y+((h-8)>>1),arrows+(end!=x+2),1,fg,UI_WHITE,GFX_FONT_6X8);
            if (end!=x+2) break;
        }
        fill(x+12,y,2,h,UI_BLACK);
        fill(x+w-14,y,2,h,UI_BLACK);
    }
    if (!track.size) {
        fill(track.top,y,track.bottom-track.top,h,UI_LIGHT);
        return;
    }
    end=track.thumb+track.size;
    fill(track.top,y,track.thumb-track.top,h,UI_LIGHT);
    fill(track.thumb,y,track.size,h,slider && focused() ? UI_DARK : UI_WHITE);
    fill(end,y,track.bottom-end,h,UI_LIGHT);
    if (track.thumb>track.top) fill(track.thumb-2,y,2,h,UI_BLACK);
    if (end<track.bottom) fill(end,y,2,h,UI_BLACK);
}

/* --- MATRIX ----------------------------------------------------------------- */

struct cells cells;

/** Equal cells. A line belongs to the cell on its right or below. */
void measure_cells(void)
{
    cells.cols=what->count;
    cells.rows=what->count>>8;
    cells.w=(uint16_t)(here.r.right-here.r.left-2)/cells.cols & ~1;
    cells.h=(uint16_t)(here.r.bottom-here.r.top-1)/cells.rows;
}

void invert_cell(uint16_t n)
{
    measure_cells();
    if (n<(uint16_t)cells.cols*cells.rows)
        invert(here.r.left+2+(n%cells.cols)*cells.w,here.r.top+1+(n/cells.cols)*cells.h,
               cells.w-2,cells.h-1);
}

void draw_matrix(void)
{
    uint8_t c=what->state>>8,bg,fg,line,small=what->flags & KV_SMALL,cw=small ? 4 : 6;
    uint8_t row,col,n;
    int x,y=here.r.top,w,h;
    const char *s=label(0);
    if (!c) c=3;
    bg=c & 15;
    fg=ink(c>>4);
    line=what->flags & KV_BORDER ? UI_BLACK : UI_LIGHT;
    measure_cells();
    w=cells.cols*cells.w+2;
    h=cells.rows*cells.h+1;
    x=here.r.left;
    fill(x,y,w,h,bg);
    for (row=0; row<=cells.rows; ++row) fill(x,y+row*cells.h,w,1,line);
    for (col=0; col<=cells.cols; ++col) fill(x+col*cells.w,y,2,h,line);
    for (row=0; row<cells.rows; ++row) {
        x=here.r.left;
        for (col=0; col<cells.cols; ++col) {
            n=strlen(s);
            if (n && y<clip->bottom && y+cells.h>clip->top)
                text(x+(((cells.w+2-n*cw)>>1) & ~1),y+((cells.h-(small ? 4 : 6))>>1),s,n,fg,bg,
                     small ? GFX_FONT_4X6 : GFX_FONT_6X8);
            s+=n+1;
            x+=cells.w;
        }
        y+=cells.h;
    }
    invert_cell(what->pos);
}

/* --- GRID ------------------------------------------------------------------- */

uint8_t cursor_shows(void)
{
    return what->state!=KV_NO_ROW && focused() && in_front() && (what->flags & KV_ENABLED);
}

/** Invert the place of the cursor. */
void grid_cursor(void)
{
    uint8_t cw=char_width(lp.font);
    uint16_t row=what->text-what->pos;
    if (what->text>=what->pos && row<lp.rows && what->state<lp.cols>>1)
        invert(lp.text+what->state*cw,lp.r.top+((int)row<<3),cw,8);
}

uint8_t row_used;
int wide;

/** The chip moves a picture slowly, and most lines are short. So only as much
 * of a grid moves as its longest visible line needs, with one place for the
 * cursor. Rows that have not arrived are grey in their whole width. */
void measure_rows(uint16_t count)
{
    uint16_t row=what->pos;
    uint8_t k,m,most=0;
    int w;
    wide=lp.r.right-lp.r.left;
    if (what->kind!=KV_GRID) return;
    for (k=lp.rows; k && row<count; --k,++row) {
        m=*row_at(ls,row);
        if (m==MISSING) return;
        if (m>most) most=m;
    }
    k=most>>1;
    if (what->state<128 && what->state>k) k=what->state;
    w=lp.text-lp.r.left+(k+1)*char_width(lp.font);
    if (w<wide) wide=w;
}

/** from counts bytes. Neighbours of the same colours are one text. */
void grid_row(uint16_t row, uint8_t from)
{
    static char run[128];
    int y=lp.r.top+((int)(row-what->pos)<<3),x=lp.text;
    uint8_t cw=char_width(lp.font),n=0,k,colour,bg=UI_WHITE;
    const uint8_t *p=row_at(ls,row);
    if (row<what->count) {
        n=*p++;
        if (n==MISSING) {
            n=0;
            bg=UI_LIGHT;
        }
    }
    if (from) {
        x+=(from>>1)*cw;
        p+=from;
        n=n>from ? n-from : 0;
    } else fill(lp.r.left,y,lp.text-lp.r.left,8,bg);
    while (n) {
        colour=p[1];
        k=0;
        do {
            run[k++]=*p;
            p+=2;
            n-=2;
        } while (n && p[1]==colour);
        if (!colour) colour=3;
        if (cw==4) {
            fill(x,y,k<<2,1,colour & 15);
            fill(x,y+7,k<<2,1,colour & 15);
        }
        text(x,y+(cw==4),run,k,ink(colour>>4),colour & 15,lp.font);
        x+=k*cw;
    }
    {
        int end=!row_used ? lp.r.right : lp.text+(row_used>>1)*cw;
        if (x<end) fill(x,y,end-x,8,bg);
    }
    /* The cursor may stand before from, where nothing was drawn. */
    if (row==what->text && cursor_shows() && what->state>=from>>1) grid_cursor();
}

/* --- IMAGE ------------------------------------------------------------------ */

/** Everything inside clip, which contains only rows of the picture. */
void image_rows(void)
{
    static uint8_t line[256];
    uint8_t deep=what->state & KV_DEEP,n,k,b,skip,bytes;
    uint16_t row;
    const uint8_t *p;
    uint8_t *to;
    int y;
    bytes=(uint16_t)(clip->right-clip->left)>>1;
    skip=(uint16_t)(clip->left-lp.r.left)>>1;
    if (gfx_upload_begin(clip->left,clip->top,clip->right-clip->left,clip->bottom-clip->top)<0) return;
    for (y=clip->top; y<clip->bottom; ++y) {
        row=what->pos+(uint16_t)(y-lp.r.top);
        memset(line,UI_LIGHT*17,sizeof line);
        if (row<what->count) {
            p=row_at(ls,row);
            n=*p++;
            if (n!=MISSING) {
                if (deep) memcpy(line,p,n);
                else for (to=line,k=n; k; --k) {
                    b=*p++;
                    *to++=(b>>2 & 0x30)|(b>>4 & 3);
                    *to++=(b<<2 & 0x30)|(b & 3);
                }
            }
        }
        (void)gfx_upload_write(line+skip,bytes);
        if (!((uint8_t)y & 15)) follow();
    }
    (void)gfx_upload_end();
}
