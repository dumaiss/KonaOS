/** Looks of tabs, toggles and cycles, and the way to those in cells.c. */
#include "widgets.h"

static uint8_t focused(void)
{
    return window[window_of].focus==which;
}

/* --- TABS ------------------------------------------------------------------- */

/** Tabs share the line between them. The active one is open below. */
static void draw_tabs(void)
{
    int x=here.r.left,y=here.r.top;
    const char *s=label(0);
    uint8_t k,n,bg,fg=ink(UI_BLACK);
    for (k=0; k<(uint8_t)what->count; ++k) {
        n=strlen(s);
        bg=k==what->state ? UI_WHITE : UI_LIGHT;
        fill(x,y,2,13,fg);
        fill(x+2,y,6*n+14,1,fg);
        fill(x+2,y+1,6*n+12,2,bg);
        fill(x+2,y+3,6,8,bg);
        fill(x+8+6*n,y+3,6,8,bg);
        text(x+8,y+3,s,n,fg,bg,GFX_FONT_6X8);
        fill(x+2,y+11,6*n+12,1,bg);
        fill(x+2,y+12,6*n+12,1,k==what->state ? bg : fg);
        if (k==what->state && focused()) fill(x+8,y+11,6*n,1,UI_DARK);
        x+=6*n+14;
        s+=n+1;
    }
    fill(x,y,2,13,fg);
    fill(x+2,y,here.r.right-x-2,12,UI_WHITE);
    fill(x+2,y+12,here.r.right-x-2,1,fg);
}

/* --- TOGGLE and CYCLE ------------------------------------------------------- */

static void draw_toggle(void)
{
    int x=here.r.left,y=here.r.top;
    const char *s=label(0);
    uint8_t n=strlen(s),k,fg=ink(UI_BLACK);
    frame(x,y,14,7,1,fg);
    fill(x+2,y+1,10,5,UI_WHITE);
    if (what->state & KV_ON) {
        if (what->state & 127) fill(x+4,y+2,6,3,fg);
        else for (k=0; k<5; ++k) {
            fill(x+2+(k<<1),y+1+k,2,1,fg);
            fill(x+10-(k<<1),y+1+k,2,1,fg);
        }
    }
    text(x+20,y,s,n,fg,UI_WHITE,GFX_FONT_6X8);
    fill(x+20,y+8,6*n,1,focused() ? UI_BLACK : UI_WHITE);
}

static void draw_cycle(void)
{
    static const char arrows[2]={0x12,0x1f};
    int x=here.r.left,y=here.r.top,right=here.r.right,end;
    const char *s=label(what->pos);
    uint8_t n=strlen(s),fg=ink(UI_BLACK),room=(uint16_t)(right-x-20)/6;
    if (n>room) n=room;
    end=x+4+6*n;
    frame(x,y,right-x,12,1,fg);
    fill(x+2,y+1,right-x-16,1,UI_WHITE);
    fill(x+2,y+2,2,9,UI_WHITE);
    fill(end,y+2,right-14-end,9,UI_WHITE);
    text(x+4,y+2,s,n,fg,UI_WHITE,GFX_FONT_6X8);
    fill(x+4,y+10,6*n,1,focused() ? UI_BLACK : UI_WHITE);
    fill(right-14,y+1,2,10,fg);
    fill(right-12,y+1,10,10,UI_WHITE);
    text(right-10,y+2,arrows+(what->count>4),1,fg,UI_WHITE,GFX_FONT_6X8);
}

void looks(void)
{
    switch (what->kind) {
    case KV_TABS: draw_tabs(); break;
    case KV_TOGGLE: draw_toggle(); break;
    case KV_CYCLE: draw_cycle(); break;
    case KV_SCROLLBAR: draw_across(); break;
    case KV_MATRIX: draw_matrix(); break;
    }
}
