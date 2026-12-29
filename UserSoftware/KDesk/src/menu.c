/** The menu bar and its menus. A menu is not stored as a whole: entry()
 * makes one line of it at a time, from tables, names or window titles. */
#include "desk.h"
#include "kos/keyboard.h"

enum { CUP, PROGRAM_LIST, WINDOW_MENU, HEADS };
struct head {
    int x;
    uint8_t span;
};
static struct head heads[HEADS];
static const char *const titles[HEADS]={0,"Programs","Window"};

/** One line of a menu. Command zero is a rule. */
static struct {
    uint16_t command;
    int key;
    uint8_t flags;
    char text[ENTRY_TEXT+1];
} it;
enum { GRAY=1, MARKED=2 };

#define LINES 24u /* of one menu */
static uint8_t kind[LINES]; /* 0 rule, 1 usable, 2 gray */
static uint8_t open_head,lines,row; /* open_head is NONE without a menu */
static uint8_t held;
uint8_t menu_suppress;
static struct ui_rect box;

uint8_t menu_open(void)
{
    return open_head!=NONE;
}

static void line(const char *text, uint16_t command, int key)
{
    (void)strlcpy(it.text,text,sizeof it.text);
    it.command=command;
    it.key=key;
}

/** Window menu: seven fixed lines, then all windows. */
static uint8_t window_line(uint8_t i)
{
    uint8_t any=desk.count!=0,f=desk.front,full=any && desk.slot[f].full,k;
    uint8_t found=0,size=any && (window[f].flags & KV_SIZABLE);
    switch (i) {
    case 0: line(full ? "Restore" : "Maximize",DO_FULL,CTRL_R); any=size; break;
    case 1: line("Minimize",DO_MINIMIZE,0); break;
    case 2: line("Move",DO_MOVE,0); any=any && !full; break;
    case 3: line("Size",DO_SIZE,0); any=size && !full; break;
    case 4: return 1;
    case 5: line("Close",DO_CLOSE,CTRL_W); break;
    case 6: return 1;
    default:
        i-=7;
        for (k=0; k<WINDOWS; ++k)
            if (window[k].owner && (desk.slot[k].open || window[k].minimized) &&
                (found=1,!i--)) {
                line(window[k].title[0] ? (const char *)window[k].title : "(no title)",DO_WINDOW+k,0);
                if (any && k==f) it.flags=MARKED;
                return 1;
            }
        if (i || found) return 0;
        line("(no windows)",DO_WINDOW,0);
        any=0;
    }
    if (!any) it.flags=GRAY;
    return 1;
}

/** Make line i of a menu in it. Return zero after the last one. */
static uint8_t entry(uint8_t head, uint8_t i)
{
    memset(&it,0,sizeof it);
    if (head==CUP) {
        if (!i) line("About KView...",DO_ABOUT,0);
        else if (i==2) line("Return to Shell",DO_QUIT,0);
        return i<3;
    }
    if (head==WINDOW_MENU) return window_line(i);
    if (i>=programs+4) return 0;
    if (!i) line("ZShell",DO_START,0);
    else if (i==programs+3) line("Read the folder again",DO_RESCAN,0);
    else if (i>1 && i<programs+2) line(names[i-2],DO_START+i-1,0);
    return 1;
}

/** "^S" for Ctrl+S, "F5" and so on. Return its length. */
static uint8_t key_name(char *to)
{
    uint8_t n=0;
    if (it.key>0 && it.key<27) {
        to[n++]='^';
        to[n++]=it.key+64;
    } else if (it.key>=KEY_F1 && it.key<=KEY_F12) {
        n=it.key-KEY_F1+1;
        to[0]='F';
        to[1]=n<10 ? '0'+n : '1';
        if (n>=10) to[2]='0'+n-10;
        n=n<10 ? 2 : 3;
    }
    return n;
}

/* --- Drawing ---------------------------------------------------------------- */

static const struct ui_rect screen={0,0,UI_WIDTH,UI_HEIGHT};

/** Packed cup. One byte holds a pair of equal pixels. */
static const uint8_t cup[]={
    0x33,0x33,0x33,0x00,0x33,0x33,0x00,0x33,0x33,0x33,0x33,0x33,
    0x33,0x33,0x00,0x33,0x33,0x33,0x33,0x00,0x33,0x33,0x33,0x33,
    0x33,0x33,0x33,0x00,0x33,0x33,0x00,0x33,0x33,0x33,0x33,0x33,
    0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x33,
    0x00,0x33,0x33,0x33,0x33,0x33,0x33,0x00,0x33,0x33,0x00,0x33,
    0x00,0x33,0x33,0x33,0x33,0x33,0x33,0x00,0x00,0x00,0x00,0x33,
    0x33,0x00,0x00,0x00,0x00,0x00,0x00,0x33,0x33,0x33,0x33,0x33,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
};

/** The title of a maximized window stands at the right end of the bar. */
void bar_title(void)
{
    const char *s;
    uint8_t n;
    int left=heads[HEADS-1].x+heads[HEADS-1].span;
    clip=&screen;
    fill(left,0,UI_WIDTH-left,10,UI_WHITE);
    if (!desk.count || !desk.slot[desk.front].full) return;
    s=window[desk.front].title;
    n=strlen(s);
    text(UI_WIDTH-8-4*n,2,s,n,UI_DARK,UI_WHITE,GFX_FONT_4X6);
}

void bar_draw(void)
{
    uint8_t i,n;
    int x=4;
    open_head=NONE;
    held=menu_suppress=0;
    clip=&screen;
    fill(0,0,UI_WIDTH,10,UI_WHITE);
    fill(0,10,UI_WIDTH,1,UI_BLACK);
    if (gfx_upload_begin(10,1,24,9)>=0) {
        (void)gfx_upload_write(cup,sizeof cup);
        (void)gfx_upload_end();
    }
    for (i=0; i<HEADS; ++i) {
        heads[i].x=x;
        heads[i].span=36;
        if (titles[i]) {
            n=strlen(titles[i]);
            heads[i].span=6*n+12;
            text(x+6,1,titles[i],n,UI_BLACK,UI_WHITE,GFX_FONT_6X8);
        }
        x+=heads[i].span;
    }
    bar_title();
}

static void head_invert(void)
{
    invert(heads[open_head].x,0,heads[open_head].span,10);
}

/** Line i, whose top is y. */
static void draw_line(uint8_t i, int y, uint8_t lit)
{
    uint8_t fg=lit ? UI_WHITE : UI_BLACK,bg=lit ? UI_BLACK : UI_WHITE,n;
    int x=box.left,w=box.right-x;
    char name[4];
    (void)entry(open_head,i);
    if (!it.command) {
        fill(x+2,y+2,w-4,1,UI_BLACK);
        return;
    }
    if (kind[i]==2) fg=UI_DARK;
    fill(x+2,y,w-4,10,bg);
    if (it.flags & MARKED) fill(x+6,y+3,4,4,fg);
    text(x+14,y+1,it.text,strlen(it.text),fg,bg,GFX_FONT_6X8);
    n=key_name(name);
    if (n) text(box.right-8-6*n,y+1,name,n,fg,bg,GFX_FONT_6X8);
}

static int top(uint8_t i)
{
    int y=box.top+1;
    uint8_t k;
    for (k=0; k<i; ++k) y+=kind[k] ? 10 : 5;
    return y;
}

static void choose(uint8_t i)
{
    if (i==row) return;
    if (row!=NONE) draw_line(row,top(row),0);
    row=i;
    if (row!=NONE) draw_line(row,top(row),1);
}

/** Measure, save what is below, then draw. */
static void popup(uint8_t head)
{
    uint8_t i,n,widest=0;
    char name[4];
    int h=2,w;
    open_head=head;
    row=NONE;
    for (i=0; i<LINES && entry(head,i); ++i) {
        kind[i]=!it.command ? 0 : it.flags & GRAY ? 2 : 1;
        h+=kind[i] ? 10 : 5;
        n=key_name(name);
        n=strlen(it.text)+(n ? n+2 : 0);
        if (n>widest) widest=n;
    }
    lines=i;
    w=6*widest+22;
    if (w<100) w=100;
    box.left=heads[head].x;
    if (box.left+w>UI_WIDTH) box.left=UI_WIDTH-w;
    box.top=UI_BAR_HEIGHT;
    box.right=box.left+w;
    box.bottom=box.top+h;
    clip=&screen;
    head_invert();
    copy_raw(box.left,box.top,box.left,256,w,h);
    fill(box.left,box.top,w,h,UI_WHITE);
    frame(box.left,box.top,w,h,1,UI_BLACK);
    for (i=0; i<lines; ++i) draw_line(i,top(i),0);
}

static void put_away(void)
{
    head_invert();
    copy_raw(box.left,256,box.left,box.top,box.right-box.left,box.bottom-box.top);
    open_head=NONE;
    held=0;
}

static uint16_t finish(uint8_t i)
{
    uint16_t command=MENU_CONSUMED;
    if (i!=NONE && entry(open_head,i)) command=it.command;
    put_away();
    return command;
}

static void change(uint8_t head)
{
    uint8_t was=held;
    if (menu_open()) put_away();
    held=was;
    popup(head);
}

/** The next usable line. */
static void step(uint8_t up)
{
    uint8_t i=row,left;
    for (left=lines; left--; ) {
        if (up) i=!i || i==NONE ? lines-1 : i-1;
        else i=i==NONE || i+1==lines ? 0 : i+1;
        if (kind[i]==1) {
            choose(i);
            return;
        }
    }
}

static uint8_t head_at(int x, int y)
{
    uint8_t i;
    if (y<10)
        for (i=0; i<HEADS; ++i)
            if (x>=heads[i].x && x<heads[i].x+heads[i].span) return i;
    return NONE;
}

static uint8_t line_at(int x, int y)
{
    uint8_t i;
    y-=box.top+1;
    if (y>=0 && x>=box.left+2 && x<box.right-2)
        for (i=0; i<lines; ++i) {
            y-=kind[i] ? 10 : 5;
            if (y<0) return kind[i]==1 ? i : NONE;
        }
    return NONE;
}

/**
 * Implementation walkthrough:
 * 1. A lost mouse closes a menu held open by it. Buttons still down after a
 *    menu, a dialog or a drag count for nothing until all are up.
 * 2. Keys come before the pointer.
 * 3. A menu opens at the press. It stays open if the title is released, and
 *    acts where the button goes up.
 */
uint16_t menu_event(const struct ui_event *e)
{
    int key=e->key;
    uint8_t left=e->pressed & MOUSE_LEFT,down=e->buttons & MOUSE_LEFT,i;
    uint8_t blocked=menu_suppress;
    /* Phase 1. */
    if (!e->present && held) {
        menu_suppress=1;
        put_away();
        return MENU_CONSUMED;
    }
    if (blocked && e->present && !e->buttons) menu_suppress=0;
    /* Phase 2. */
    clip=&screen;
    if (key==KEY_F10 || (menu_open() && (key==KEY_ESC || key==KEY_UP || key==KEY_DOWN ||
                                         key==KEY_LEFT || key==KEY_RIGHT || key=='\r'))) {
        held=0;
        menu_suppress=e->buttons || (blocked && !e->present);
        if (!menu_open()) popup(CUP);
        else if (key==KEY_ESC || key==KEY_F10) return finish(NONE);
        else if (key=='\r') return row==NONE ? MENU_CONSUMED : finish(row);
        else if (key==KEY_LEFT) change(open_head ? open_head-1 : HEADS-1);
        else if (key==KEY_RIGHT) change(open_head+1==HEADS ? 0 : open_head+1);
        step(key==KEY_UP);
        return MENU_CONSUMED;
    }
    if (!menu_open() && key) return MENU_PASS;
    if (blocked) return MENU_CONSUMED;
    if (!e->present || !(e->pressed || e->released || e->moved))
        return menu_open() ? MENU_CONSUMED : MENU_PASS;
    /* Phase 3. */
    i=head_at(e->x,e->y);
    if (!menu_open()) {
        if (!left || i==NONE) return MENU_PASS;
        held=down;
        popup(i);
        return MENU_CONSUMED;
    }
    if (e->pressed & MOUSE_RIGHT) {
        menu_suppress=e->buttons;
        return finish(NONE);
    }
    if (left) held=MOUSE_LEFT;
    if (i!=NONE) {
        held=down;
        if (i==open_head) choose(NONE);
        else change(i);
        return MENU_CONSUMED;
    }
    i=line_at(e->x,e->y);
    if (left && i==NONE) {
        menu_suppress=e->buttons;
        return finish(NONE);
    }
    if (held && !down) return finish(i);
    choose(i);
    return MENU_CONSUMED;
}

/* --- The desktop's own panel ------------------------------------------------ */

static uint8_t armed,lit;

static void panel_button(void)
{
    invert(224,116,64,15);
    lit^=1;
}

/** Two lines and a button. The covered pixels wait beside the screen. */
void panel(void)
{
    const char *first="KView, the KonaOS desktop",*second="New version with window sizes, step 2";
    if (alert[0]) {
        first=alert;
        second="";
    }
    armed=lit=0;
    clip=&screen;
    copy_raw(100,76,100,256,312,64);
    fill(100,76,312,64,UI_WHITE);
    frame(100,76,312,64,2,UI_BLACK);
    text(256-((3*strlen(first)+1)&~1),86,first,strlen(first),UI_BLACK,UI_WHITE,GFX_FONT_6X8);
    text(256-((3*strlen(second)+1)&~1),98,second,strlen(second),UI_BLACK,UI_WHITE,GFX_FONT_6X8);
    frame(224,116,64,15,2,UI_BLACK);
    text(250,119,"OK",2,UI_BLACK,UI_WHITE,GFX_FONT_6X8);
}

/** Return one when the panel has gone. */
uint8_t panel_event(const struct ui_event *e)
{
    uint8_t inside=e->x>=224 && e->x<288 && e->y>=116 && e->y<131;
    uint8_t done=e->key==KEY_ESC || e->key=='\r';
    clip=&screen;
    if (menu_suppress) {
        if (e->present && !e->buttons) menu_suppress=0;
    } else if (!e->present) armed=0;
    else {
        if ((e->pressed & MOUSE_LEFT) && inside) armed=1;
        if (armed && !(e->buttons & MOUSE_LEFT)) {
            done|=inside;
            armed=0;
        }
    }
    if (!done) {
        if (lit!=(armed && inside)) panel_button();
        return 0;
    }
    menu_suppress=e->buttons;
    alert[0]=0;
    copy_raw(100,256,100,76,312,64);
    return 1;
}
