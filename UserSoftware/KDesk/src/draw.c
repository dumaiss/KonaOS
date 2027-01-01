/** Clipped fills and texts. */
#include "desk.h"

const struct ui_rect *clip;
uint8_t shift;
static int error;
static uint8_t drawn;

int draw_error(void)
{
    int rc=error;
    error=0;
    return rc;
}

/** Reduce a rectangle to clip. Return zero if nothing is left. */
static uint8_t cut(struct ui_rect *r, int x, int y, int w, int h)
{
    r->left=x;
    r->top=y;
    r->right=x+w;
    r->bottom=y+h;
    return !error && ui_intersect(r,r,clip);
}

/** Draw a visible rectangle, which can lie around the end of the page. */
static void area(const struct ui_rect *r, uint8_t colour, enum gfx_op op)
{
    int y=(uint8_t)(r->top+shift),h=r->bottom-r->top,first=256-y;
    if (h>first) {
        error=gfx_fill_rect(r->left,y,r->right-r->left,first,colour,op);
        y=0;
        h-=first;
    }
    error|=gfx_fill_rect(r->left,y,r->right-r->left,h,colour,op);
}

void fill(int x, int y, int w, int h, uint8_t colour)
{
    struct ui_rect r;
    if (cut(&r,x,y,w,h))
        area(&r,colour,GFX_OP_COPY);
}

void flip(int x, int y, int w, int h, uint8_t colour)
{
    struct ui_rect r;
    if (cut(&r,x,y,w,h))
        area(&r,colour,GFX_OP_XOR);
}

void invert(int x, int y, int w, int h)
{
    flip(x,y,w,h,3);
}

/** side 1: one row and two pixels, side 2: twice that. */
void frame(int x, int y, int w, int h, uint8_t side, uint8_t colour)
{
    uint8_t across=side<<1;
    fill(x,y,w,side,colour);
    fill(x,y+h-side,w,side,colour);
    fill(x,y+side,across,h-(side<<1),colour);
    fill(x+w-across,y+side,across,h-(side<<1),colour);
}

void copy(int from_x, int from_y, int x, int y, int w, int h)
{
    struct ui_rect r;
    if (cut(&r,x,y,w,h))
        copy_raw(from_x+r.left-x,from_y+r.top-y,r.left,r.top,r.right-r.left,r.bottom-r.top);
}

/** On a shifted display one side is always beside the screen, so the order
 * of the parts does not matter. */
void copy_raw(int from_x, int from_y, int x, int y, int w, int h)
{
    int part=h,*line=from_y<256 ? &from_y : &y;
    if (shift) {
        *line=(uint8_t)(*line+shift);
        if (h>256-*line) part=256-*line;
    }
    if (!error) error=gfx_copy_rect(from_x,from_y,x,y,w,part);
    if (part==h || error) return;
    from_y+=part;
    y+=part;
    *line=0;
    error=gfx_copy_rect(from_x,from_y,x,y,w,h-part);
}

static uint8_t band(struct ui_rect *r, int x, int y, int right, int bottom)
{
    if (x>=right || y>=bottom) return 0;
    r->left=x;
    r->top=y;
    r->right=right;
    r->bottom=bottom;
    return 1;
}

uint8_t exposed(struct ui_rect *out, const struct ui_rect *a, const struct ui_rect *b)
{
    struct ui_rect r;
    uint8_t n;
    if (!ui_intersect(&r,a,b)) {
        *out=*a;
        return 1;
    }
    n=band(out,a->left,a->top,a->right,r.top);
    n+=band(out+n,a->left,r.bottom,a->right,a->bottom);
    n+=band(out+n,a->left,r.top,r.left,r.bottom);
    return n+band(out+n,r.right,r.top,a->right,r.bottom);
}

int char_width(uint8_t font)
{
    return font==GFX_FONT_4X6 ? 4 : 6;
}

/**
 * Implementation walkthrough:
 * 1. Drop the characters that lie completely outside.
 * 2. Draw directly if the rest is visible as a whole. Letters cannot be
 *    cut, so otherwise draw beside the screen and copy the visible part.
 */
void text(int x, int y, const char *s, uint8_t n, uint8_t fg, uint8_t bg, uint8_t font)
{
    struct gfx_text_style style;
    uint8_t cw=font==GFX_FONT_4X6 ? 4 : 6,h=font==GFX_FONT_4X6 ? 6 : 8;
    int w;
    if (error || y>=clip->bottom || y+h<=clip->top) return;
    /* Phase 1. */
    while (n && x+cw<=clip->left) { x+=cw; ++s; --n; }
    w=clip->right-x;
    if (w<=0) return;
    if (w<n*cw) n=(uint16_t)(w+cw-1)/cw;
    if (!n) return;
    /* Phase 2. */
    w=n*cw;
    style.fg=fg;
    style.bg=bg;
    style.flags=0;
    style.font=font;
    if (x>=clip->left && x+w<=clip->right && y>=clip->top && y+h<=clip->bottom &&
        (uint8_t)(y+shift)<=248)
        error=gfx_text_n(x,(uint8_t)(y+shift),s,n,&style);
    else {
        error=gfx_text_n(0,STRIP,s,n,&style);
        copy(0,STRIP,x,y,w,h);
    }
    drawn+=n;
    if (drawn>=48) {
        drawn=0;
        follow();
    }
}
