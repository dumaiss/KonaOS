/** The menu bar and its menus. A menu is not stored as a whole: entry()
 * makes one line of it at a time, from tables, names or window titles. */
#include "widgets.h"
#include "kos/keyboard.h"
#include "kos/screen.h"

/** Cup, menus of the front window, Window. APPS and STOPS open beside the cup. */
#define HEADS (KV_MENUS_EACH+2u)
#define CUP 0
#define APPS HEADS
#define STOPS (HEADS+1u)
#define ITEMS (HEADS+2u) /* of a cycle, not in the bar */
#define FIELD (HEADS+3u) /* of a text field */
struct head {
    int x;
    uint8_t span;
};
static struct head heads[HEADS];
static uint8_t last;    /* number of the Window menu */
static uint8_t shown;   /* window whose menus are in the bar, or NONE */

/** One line of a menu. Command zero is a rule. */
static struct {
    uint16_t command;
    int key;
    uint8_t flags;
    char text[ENTRY_TEXT+1];
} it;
#define LINES 24u /* of one menu */
static uint8_t kind[LINES]; /* 0 rule, 1 usable, 2 gray */
static uint8_t open_head,lines,row; /* open_head is NONE without a menu */
static uint8_t held;
static uint8_t armed,lit; /* of the panel */
extern struct ui_event e;
uint8_t menu_suppress;
static struct ui_rect box;
/** The menu is at the pointer, not at the bar. FRESH: the button that opened
 * it is down, and the mouse still in its place. */
enum { FRESH=1, SETTLED };
static uint8_t context;
static int from_x,from_y;
static struct ui_rect under; /* the cup menu below APPS or STOPS */
/** Their lines in the cup menu, and how far down these are. */
#define APPS_LINE 1u
#define STOPS_LINE 6u
#define APPS_DOWN 10
#define STOPS_DOWN 55

static uint8_t beside(void)
{
    return open_head==APPS || open_head==STOPS;
}

/** The menu that opens beside a line of the cup menu, or CUP. */
static uint8_t side_menu(uint8_t i)
{
    return open_head!=CUP ? CUP : i==APPS_LINE ? APPS : i==STOPS_LINE ? STOPS : CUP;
}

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
                if (any && k==f) it.flags=KV_MARKED;
                return 1;
            }
        if (i || found) return 0;
        line("(no windows)",DO_WINDOW,0);
        any=0;
    }
    if (!any) it.flags=KV_GRAY;
    return 1;
}

/** Go to menu m of the front window, whose page is mapped. Return its title,
 * which the number of its lines follows. */
static const uint8_t *menu_at(uint8_t m)
{
    const uint8_t *p=(const uint8_t *)records+PAGE_MENUS+1;
    uint8_t k;
    while (m--) {
        while (*p++) ;
        for (k=*p++; k; --k) {
            p+=2;
            if (!(p[-2]|p[-1])) continue;
            p+=3;
            while (*p++) ;
        }
    }
    return p;
}

/** Read the line at p. Return the place after it. */
static const uint8_t *read_line(const uint8_t *p)
{
    memset(&it,0,sizeof it);
    it.command=p[0]|p[1]<<8;
    p+=2;
    if (!it.command) return p;
    it.flags=p[0];
    it.key=p[1]|p[2]<<8;
    p+=3;
    (void)strlcpy(it.text,(const char *)p,sizeof it.text);
    while (*p++) ;
    return p;
}

static uint8_t program_line(uint8_t m, uint8_t i)
{
    const uint8_t *p;
    uint8_t ok;
    if (page_map(shown)) return 0;
    p=menu_at(m);
    while (*p++) ;
    ok=i<*p++;
    if (ok) do p=read_line(p); while (i--);
    page_unmap();
    return ok;
}

/** Every key comes through here before the program gets it. Compare the
 * numbers where they are, in one pass, and never copy the texts. */
uint16_t menu_key(int key)
{
    const uint8_t *p;
    uint8_t m,k;
    uint16_t found=0;
    if (shown==NONE || shown!=desk.front || page_map(shown)) return 0;
    p=(const uint8_t *)records+PAGE_MENUS+1;
    for (m=window[shown].menus; m; --m) {
        while (*p++) ;
        for (k=*p++; k; --k) {
            if (!(p[0]|p[1])) {
                p+=2;
                continue;
            }
            if (p[3]==(uint8_t)key && p[4]==(uint8_t)((uint16_t)key>>8) && !(p[2] & KV_GRAY)) {
                found=p[0]|p[1]<<8;
                goto done;
            }
            p+=5;
            while (*p++) ;
        }
    }
done:
    page_unmap();
    return found;
}

uint8_t popup_due,popup_widget;
static uint8_t popup_window;

/** An item of the cycle. Its command is only a number. */
static uint8_t item_line(uint8_t i)
{
    uint8_t ok;
    if (page_map(popup_window)) return 0;
    aim(popup_window,popup_widget);
    ok=i<what->count;
    if (ok) {
        line(label(i),i+1,0);
        if (i==what->pos) it.flags=KV_MARKED;
    }
    page_unmap();
    return ok;
}

/** A program that the desktop started, and the first of its windows. */
static uint8_t stop_line(uint8_t i)
{
    uint8_t k,w,n,found=0;
    for (k=0; k<=BESIDE; ++k) {
        if (!started[k].name[0]) continue;
        found=1;
        if (i--) continue;
        line(started[k].name,DO_STOP+k,0);
        n=strlen(it.text);
        for (w=0; w<WINDOWS; ++w)
            if (window[w].owner && !memcmp(&client[window[w].owner-1].id,&started[k].id,sizeof started->id)) {
                if (window[w].title[0]) {
                    (void)strlcpy(it.text+n,": ",3);
                    (void)strlcpy(it.text+n+2,window[w].title,sizeof it.text-n-2);
                }
                return 1;
            }
        (void)strlcpy(it.text+n," (no window)",sizeof it.text-n);
        return 1;
    }
    if (i || found) return 0;
    line("(no programs)",DO_STOP,0);
    it.flags=KV_GRAY;
    return 1;
}

/** Make line i of a menu in it. Return zero after the last one. */
static uint8_t entry(uint8_t head, uint8_t i)
{
    memset(&it,0,sizeof it);
    if (terminal && head==1 && shown==NONE) {
        if (!i) line("Paste",DO_PASTE,0);
        else line("Quit",DO_LEAVE,0);
        return i<2;
    }
    if (head==CUP) {
        switch (i) {
        case 0: line("About KView...",DO_ABOUT,0); break;
        case 1: line("Applications",DO_APPS,0); break;
        case 3: line("Files",DO_FILES,0); break;
        case 4: line("Shell",DO_START,0); break;
        case 5: line("Settings",DO_SETTINGS,0); break;
        case 6: line("Stop a program",DO_STOPS,0); break;
        case 7: line("Return to Shell",DO_QUIT,0); break;
        }
        /* One terminal at a time, and the windows are not there. */
        if (terminal && i && i!=6) it.flags=KV_GRAY;
        return i<8;
    }
    if (head==ITEMS) return item_line(i);
    if (head==FIELD) {
        switch (i) {
        case 0: line("Cut",1,CTRL_X); break;
        case 1: line("Copy",1,CTRL_C); break;
        case 2: line("Paste",1,CTRL_V); break;
        case 4: line("Select All",1,CTRL_A); break;
        }
        return i<5;
    }
    if (head==STOPS) return stop_line(i);
    if (head==last && !terminal) return window_line(i);
    if (head!=APPS) {
        i=program_line(head-1,i);
        if (terminal && (KOS_SCREEN->app & KOS_APP_PAUSED)) it.flags|=KV_GRAY;
        return i;
    }
    if (i>=programs+2) return 0;
    if (i<programs) line(program[i].name,DO_START+1+i,0);
    else if (i>programs) line("Read the folder again",DO_RESCAN,0);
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
    0x33,0x33,0x00,0x33,0x33,0x00,0x33,0x33,0x33,0x33,0x33,0x33,
    0x33,0x33,0x33,0x00,0x33,0x33,0x00,0x33,0x33,0x33,0x33,0x33,
    0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,0x33,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x33,0x33,0x33,0x33,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x33,0x33,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x33,0x00,0x33,0x33,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x33,0x33,
    0x33,0x00,0x00,0x00,0x00,0x00,0x00,0x33,0x33,0x33,0x33,0x33,
};

/** The title of a maximized window stands at the right end of the bar, as far
 * as there is room. */
void bar_title(void)
{
    const char *s;
    uint8_t n,room;
    int left=heads[last].x+heads[last].span;
    clip=&screen;
    fill(left,0,UI_WIDTH-left,10,UI_WHITE);
    if (!desk.count || !desk.slot[desk.front].full) return;
    s=window[desk.front].title;
    n=strlen(s);
    room=(uint16_t)(UI_WIDTH-16-left)>>2;
    if (n>room) n=room;
    text(UI_WIDTH-8-4*n,2,s,n,UI_DARK,UI_WHITE,GFX_FONT_4X6);
}

/** Return the place after a title. */
static int head(uint8_t i, int x, const char *title)
{
    uint8_t n=strlen(title);
    heads[i].x=x;
    heads[i].span=6*n+12;
    text(x+6,1,title,n,UI_BLACK,UI_WHITE,GFX_FONT_6X8);
    return x+heads[i].span;
}

void bar_draw(void)
{
    uint8_t i=1;
    int x=40;
    open_head=NONE;
    held=0;
    clip=&screen;
    fill(0,0,UI_WIDTH,10,UI_WHITE);
    fill(0,10,UI_WIDTH,1,UI_BLACK);
    if (gfx_upload_begin(0,STRIP,24,9)>=0) {
        (void)gfx_upload_write(cup,sizeof cup);
        (void)gfx_upload_end();
        copy_raw(0,STRIP,10,1,24,9);
    }
    heads[CUP].x=4;
    heads[CUP].span=36;
    shown=terminal ? window[TEXT_APP].menus ? TEXT_APP : NONE : desk.count && window[desk.front].menus ? desk.front : NONE;
    if (shown!=NONE && !page_map(shown)) {
        /* Leave room for Window, whatever a program calls its menus. */
        for (; i<=window[shown].menus && x<UI_WIDTH-160; ++i)
            x=head(i,x,(const char *)menu_at(i-1));
        page_unmap();
    }
    if (terminal) {
        if (i==1) x=head(i++,x,text_name);
        last=i-1;
        KOS_SCREEN->bar=x>>1;
        return;
    }
    last=i;
    (void)head(last,x,"Window");
    bar_title();
}

void bar_update(void)
{
    if (bar_stale==2 || shown!=(desk.count && window[desk.front].menus ? desk.front : NONE))
        bar_draw();
    else bar_title();
}

static void head_invert(void)
{
    uint8_t i=beside() ? CUP : open_head;
    invert(heads[i].x,0,heads[i].span,10);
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
    if (it.flags & KV_MARKED) fill(x+6,y+3,4,4,fg);
    text(x+14,y+1,it.text,strlen(it.text),fg,bg,GFX_FONT_6X8);
    n=key_name(name);
    if (it.command==DO_APPS || it.command==DO_STOPS) {
        name[0]=0x10;
        n=1;
    }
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

/** Learn the lines of a menu. Return its width in characters. */
static uint8_t measure(uint8_t head, int *height)
{
    uint8_t i,n,widest=0;
    char name[4];
    open_head=head;
    row=NONE;
    *height=2;
    for (i=0; i<LINES && entry(head,i); ++i) {
        kind[i]=!it.command ? 0 : it.flags & KV_GRAY ? 2 : 1;
        *height+=kind[i] ? 10 : 5;
        n=key_name(name);
        if (it.command==DO_APPS || it.command==DO_STOPS) n=1;
        n=strlen(it.text)+(n ? n+2 : 0);
        if (n>widest) widest=n;
    }
    lines=i;
    return widest;
}

/** Save what is below, then draw. APPS and STOPS start beside their lines. */
static void popup(uint8_t head)
{
    uint8_t i;
    int h,w=6*measure(head,&h)+22;
    if (w<100) w=100;
    if (beside()) {
        under=box;
        box.left=under.right;
        if (box.left+w>UI_WIDTH) box.left=under.left-w;
        box.top+=head==APPS ? APPS_DOWN : STOPS_DOWN;
        if (box.top+h>UI_HEIGHT) box.top=UI_HEIGHT-h;
    } else if (head==ITEMS) {
        /* Below the cycle, above it, or where there is room. here is still
         * that of the last item_line. */
        if (w<here.r.right-here.r.left) w=here.r.right-here.r.left;
        box.left=here.r.left<0 ? 0 : here.r.left;
        if (box.left+w>UI_WIDTH) box.left=UI_WIDTH-w;
        box.top=here.r.bottom-1;
        if (box.top+h>UI_HEIGHT) box.top=here.r.top+1-h;
        if (box.top<0) box.top=UI_HEIGHT-h;
    } else if (context) {
        box.left=(from_x+5)&~1;
        if (box.left+w>UI_WIDTH) box.left=UI_WIDTH-w;
        box.top=from_y+2;
        if (box.top+h>UI_HEIGHT) box.top=UI_HEIGHT-h;
    } else {
        box.left=heads[head].x;
        if (box.left+w>UI_WIDTH) box.left=UI_WIDTH-w;
        box.top=UI_BAR_HEIGHT;
        head_invert();
    }
    box.right=box.left+w;
    box.bottom=box.top+h;
    copy_raw(box.left,box.top,box.left,256,w,h);
    fill(box.left,box.top,w,h,UI_WHITE);
    frame(box.left,box.top,w,h,1,UI_BLACK);
    for (i=0; i<lines; ++i) draw_line(i,top(i),0);
}

static void restore(void)
{
    copy_raw(box.left,256,box.left,box.top,box.right-box.left,box.bottom-box.top);
}

/** From a menu beside it back to the cup menu. */
static void leave_side(void)
{
    int h;
    uint8_t was=open_head;
    restore();
    box=under;
    (void)measure(CUP,&h);
    row=was==APPS ? APPS_LINE : STOPS_LINE; /* it is still inverted */
}

static void put_away(void)
{
    if (beside()) leave_side();
    if (open_head!=ITEMS && !context) head_invert();
    restore();
    open_head=NONE;
    held=context=0;
}

static uint16_t finish(uint8_t i)
{
    uint16_t command=MENU_CONSUMED;
    if (open_head==ITEMS) {
        put_away();
        if (i!=NONE) use_item(popup_window,popup_widget,i);
        return command;
    }
    if (i!=NONE && entry(open_head,i)) command=it.command;
    if (open_head==FIELD) {
        put_away();
        if (i!=NONE) (void)input_clip(desk.front,it.key);
        return MENU_CONSUMED;
    }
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

void menu_popup(void)
{
    uint8_t head=popup_widget;
    if (popup_due==POPUP_POINTER) {
        popup_due=0;
        if (head==POPUP_WINDOW) head=last;
        else if (head==POPUP_FIELD) head=FIELD;
        else if (head==POPUP_PROGRAM && shown==NONE) return;
        from_x=e.x;
        from_y=e.y;
        held=e.buttons & MOUSE_RIGHT;
        context=held ? FRESH : SETTLED;
        clip=&screen;
        popup(head);
        return;
    }
    popup_window=popup_due-1;
    popup_due=0;
    clip=&screen;
    popup(ITEMS);
    held=e.buttons & MOUSE_LEFT;
    if (!page_map(popup_window)) {
        aim(popup_window,popup_widget);
        lit=what->pos;
        page_unmap();
        choose(lit);
    }
}

static uint8_t head_at(int x, int y)
{
    uint8_t i;
    if (y<10 && open_head!=ITEMS && !context)
        for (i=0; i<=last; ++i)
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
    if (held==MOUSE_RIGHT) down=e->buttons & MOUSE_RIGHT;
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
        /* In a terminal the first own menu of the program, if it has any. */
        if (!menu_open()) popup(!terminal ? CUP : last>1 ? 2 : 1);
        else if (key==KEY_ESC || key==KEY_F10) return finish(NONE);
        else if (key=='\r') {
            i=side_menu(row);
            if (!i) return row==NONE ? MENU_CONSUMED : finish(row);
            popup(i);
        }
        else if ((key==KEY_LEFT || key==KEY_RIGHT) && !beside() &&
                 (open_head==ITEMS || (context && (key==KEY_LEFT || !side_menu(row)))))
            return MENU_CONSUMED;
        else if (key==KEY_LEFT) {
            if (beside()) {
                leave_side();
                return MENU_CONSUMED;
            }
            change(open_head ? open_head-1 : last);
        } else if (key==KEY_RIGHT) {
            i=side_menu(row);
            if (i) popup(i);
            else if (!context) change(beside() || open_head>=last ? CUP : open_head+1);
        }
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
    /* A click that only opened it, even if the mouse has trembled. */
    if (context==FRESH) {
        if ((uint16_t)(e->x-from_x+8)<=16 && (uint16_t)(e->y-from_y+5)<=10) {
            if (!down) {
                context=SETTLED;
                held=0;
            }
            return MENU_CONSUMED;
        }
        context=SETTLED;
    }
    if (left) held=MOUSE_LEFT;
    if (i!=NONE) {
        held=down;
        if (i==CUP && beside()) leave_side();
        if (i==open_head) choose(NONE);
        else change(i);
        return MENU_CONSUMED;
    }
    /* The cup menu stays usable beside the other one. */
    if (beside() && e->y>=under.top && e->y<under.bottom &&
        e->x>=under.left && e->x<under.right) {
        int at=e->y-under.top-1-(open_head==APPS ? APPS_DOWN : STOPS_DOWN);
        if (at>=0 && at<10) {
            choose(NONE);
            held=down;
            return MENU_CONSUMED;
        }
        leave_side();
    }
    i=line_at(e->x,e->y);
    if (side_menu(i)) {
        held=down;
        choose(i);
        popup(side_menu(i));
        return MENU_CONSUMED;
    }
    if (left && i==NONE) {
        menu_suppress=e->buttons;
        return finish(NONE);
    }
    if (held && !down) {
        /* Released where it was opened: the items stay. */
        if (i!=NONE || (open_head!=ITEMS && !context)) return finish(i);
        held=0;
    }
    choose(i);
    return MENU_CONSUMED;
}

/* --- The desktop's own panel ------------------------------------------------ */

/** OK in the middle, or Cancel and Stop. chosen is the one for Enter. */
static uint8_t chosen;
static const int button_x[]={224,168,280};

static void panel_button(void)
{
    invert(button_x[armed-1],116,64,15);
    lit^=1;
}

/** A second line inside marks the button for Enter. */
static void panel_chosen(uint8_t colour)
{
    frame(button_x[chosen]+4,118,56,11,1,colour);
}

static void centred(int x, int y, const char *s)
{
    uint8_t n=strlen(s);
    text(x-((3*n+1)&~1),y,s,n,UI_BLACK,UI_WHITE,GFX_FONT_6X8);
}

static void panel_box(uint8_t i, const char *s)
{
    frame(button_x[i],116,64,15,2,UI_BLACK);
    centred(button_x[i]+32,119,s);
}

_Static_assert(sizeof it.text>=LOGO_WIDTH/2,"a row of the logo");

/** From ROM, a row at a time: there is no room for it here. */
static void logo(void)
{
    uint8_t n=LOGO_HEIGHT;
    int fd=open("/system/logo.g6",KFS_O_READ);
    (void)gfx_upload_begin(114,85,LOGO_WIDTH,LOGO_HEIGHT);
    do {
        (void)read(fd,it.text,LOGO_WIDTH/2);
        (void)gfx_upload_write(it.text,LOGO_WIDTH/2);
    } while (--n);
    (void)gfx_upload_end();
    (void)close(fd);
}

/** Two lines and one or two buttons. The covered pixels wait beside the
 * screen. */
void panel(void)
{
    const char *first="KView, the KonaOS desktop",*second="Files, windows and programs";
    uint8_t n;
    int x;
    if (alert[0]) {
        first=alert;
        second="";
        stopping=0; /* it is cleared after the panel in any case */
    } else if (stopping==SILENT) {
        first="The program does not answer. Stop it?";
        second="Unsaved work will be lost.";
    } else if (stopping==LEAVING) {
        first="Programs are still open. Leave?";
        second="Unsaved work will be lost.";
    } else if (stopping) {
        n=strlcpy(it.text,"Stop ",sizeof it.text);
        n+=strlcpy(it.text+n,started[stopping-1].name,sizeof started->name);
        (void)strlcpy(it.text+n,"?",2);
        first=it.text;
        second="Unsaved work will be lost.";
    }
    armed=lit=chosen=0;
    clip=&screen;
    copy_raw(100,76,100,256,312,64);
    fill(100,76,312,64,UI_WHITE);
    frame(100,76,312,64,2,UI_BLACK);
    x=256;
    if (!alert[0] && !stopping) { logo(); x=292; }
    centred(x,86,first);
    centred(x,98,second);
    if (stopping) {
        panel_box(1,"Cancel");
        panel_box(2,stopping==LEAVING ? "Leave" : "Stop");
        chosen=1;
        panel_chosen(UI_BLACK);
    } else panel_box(0,"OK");
}

/** Button under the pointer plus one, or zero. */
static uint8_t panel_at(const struct ui_event *e)
{
    uint8_t i=chosen ? 1 : 0,end=chosen ? 2 : 0;
    if (e->present && e->y>=116 && e->y<131)
        for (; i<=end; ++i)
            if (e->x>=button_x[i] && e->x<button_x[i]+64) return i+1;
    return 0;
}

/** Keys and the mouse both name a button in done, plus one. armed is the one
 * that the mouse holds. */
uint8_t panel_event(const struct ui_event *e)
{
    uint8_t over=panel_at(e),done=0;
    clip=&screen;
    if (e->key=='\r') done=chosen+1;
    else if (e->key==KEY_ESC) done=chosen ? 2 : 1;
    else if (chosen && (e->key==KEY_LEFT || e->key==KEY_RIGHT || e->key=='\t')) {
        if (lit) panel_button();
        armed=0;
        panel_chosen(UI_WHITE);
        chosen^=3;
        panel_chosen(UI_BLACK);
    }
    if (menu_suppress) {
        if (e->present && !e->buttons) menu_suppress=0;
    } else if (armed && !(e->buttons & MOUSE_LEFT) && e->present && !done) {
        if (over==armed) done=over;
    }
    if (!done) {
        if (armed && lit!=(over==armed)) panel_button();
        if (!e->present || !(e->buttons & MOUSE_LEFT)) armed=0;
        if (!menu_suppress && over && (e->pressed & MOUSE_LEFT)) {
            armed=over;
            if (e->buttons & MOUSE_LEFT) panel_button();
            else done=over;
        }
        if (!done) return PANEL_STAYS;
    }
    menu_suppress=e->buttons;
    alert[0]=0;
    copy_raw(100,256,100,76,312,64);
    return done==3 ? PANEL_STOP : PANEL_GONE;
}
