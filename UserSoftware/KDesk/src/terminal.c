/** Text programs below the menu bar. The program draws its text itself, and
 * the desktop the bar, its menus and the pointer. A lock in common memory
 * keeps them apart, see kos/screen.h. */
#include "act.h"
#include "kos/screen_lock.h"
#include "kos/keyboard.h"
#include "kos/xmem.h"
#include "kos/timer.h"

uint8_t terminal;
static uint8_t have; /* the lock */

/** The program holds it for one piece of drawing, and looks at want before
 * the next. If it ended with the lock, a second is long enough to know. */
static void hold(void)
{
    uint8_t left=160;
    if (have) return;
    KOS_SCREEN->want=1;
    while (!kos_screen_try() && --left) (void)kos_wait_any(0,0,1,0);
    have=1;
    shift=KOS_SCREEN->origin-KOS_SCREEN_BAR;
    (void)gfx_set_origin(shift);
}

static void leave(void)
{
    (void)gfx_wait();
    KOS_SCREEN->pointer=state.y;
    have=0;
    kos_screen_give();
    KOS_SCREEN->want=0;
}

/* --- The program in front --------------------------------------------------- */

#define CELL_WIDTH 6
#define PATIENCE 117188UL /* three seconds of the timer for a command */
static struct {
    uint16_t command;   /* chosen and not yet sent, or zero */
    uint8_t buttons;    /* pressed in the text and still held */
    uint8_t pressed,released,col,row; /* to send */
    int wheel;
    uint8_t told_col,told_row;
    uint32_t since;     /* the program should have read a command */
} app;

/** Take over new menus. If they are being written once more, the program
 * will say so again. */
static void news(void)
{
    uint16_t length=0;
    uint8_t all=KOS_SCREEN->news;
    int page;
    KOS_SCREEN->news=0;
    if (KOS_SCREEN->app & KOS_APP_MENUS) {
        page=xopen(KOS_SCREEN_PAGE);
        if (page<0) return;
        if (xread(page,KOS_SCREEN_MENUS,&length,2)!=2 || length>sizeof block ||
            xread(page,KOS_SCREEN_MENUS+2,block,length)!=length) length=0;
        (void)xfree(page);
        if (!length) return;
    }
    if (length || window[TEXT_APP].menus) {
        if (check_menus(TEXT_APP,length)!=KV_OK) return;
        if (all==2) bar_draw();
    }
}

/** Note what the mouse did in the text. */
static void mouse(void)
{
    uint8_t col=(uint16_t)e.x/CELL_WIDTH,row=0,gone;
    if (col>84) col=84;
    if (e.y>=KOS_SCREEN_BAR) {
        row=(uint8_t)(e.y-KOS_SCREEN_BAR)>>3;
        app.buttons|=e.pressed;
        app.wheel+=e.wheel;
        /* A click stays where it was until the program has it. */
        if (!app.pressed) {
            app.col=col;
            app.row=row;
        }
        app.pressed|=e.pressed;
    } else if (app.buttons && !app.pressed) {
        app.col=col;
        app.row=0;
    }
    gone=app.buttons & (e.released | ~e.buttons);
    app.released|=gone;
    app.buttons&=~gone;
}

/** Send one event if the last one has been read. Return ticks until the next
 * try, or KOS_FOREVER. */
static uint16_t send(void)
{
    struct kos_screen *s=(struct kos_screen *)KOS_SCREEN_BASE;
    struct kos_pid id;
    uint32_t now=0;
    uint8_t kind=0,moved=app.col!=app.told_col || app.row!=app.told_row;
    if (!(s->app & (KOS_APP_MOUSE|KOS_APP_MENUS))) {
        app.command=0;
        return KOS_FOREVER;
    }
    (void)timer_now(timer,&now);
    if (s->app & KOS_APP_MOUSE)
        kind=app.pressed ? KOS_APP_PRESS : app.released ? KOS_APP_RELEASE :
             app.wheel ? KOS_APP_WHEEL :
             moved && (app.buttons || (s->app & KOS_APP_MOTION)) ? KOS_APP_MOVE : 0;
    if (s->event) {
        if (s->event!=KOS_APP_COMMAND && !app.command) app.since=now;
        else if (now-app.since>PATIENCE) {
            stopping=SILENT;
            app.since=now;
        }
        return 3;
    }
    app.since=now;
    if (app.command) {
        s->col=app.command;
        s->row=app.command>>8;
        app.command=0;
        kind=KOS_APP_COMMAND;
    } else if (kind) {
        s->col=app.told_col=app.col;
        s->row=app.told_row=app.row;
        s->buttons=app.buttons;
        s->pressed=app.pressed;
        s->released=0;
        s->wheel=0;
        if (kind==KOS_APP_WHEEL) {
            s->wheel=app.wheel;
            app.wheel=0;
        } else {
            s->released=app.released;
            app.pressed=app.released=0;
        }
    } else return KOS_FOREVER;
    s->event=kind;
    id=s->owner;
    (void)kos_process_event(KOS_WAIT_NOTIFY,&id);
    return 3;
}

/** The bar on an empty text area. Row 0 begins at a multiple of 8. */
static void begin(uint8_t busy)
{
    struct kos_screen *s=(struct kos_screen *)KOS_SCREEN_BASE;
    memset(s,0,sizeof *s);
    s->smooth=1;
    s->origin=16;
    s->want=1;
    terminal=have=1;
    memset(&app,0,sizeof app);
    selecting=0;
    (void)check_menus(TEXT_APP,0);
    shift=16-KOS_SCREEN_BAR;
    (void)gfx_set_origin(shift);
    bar_draw();
    fill(0,UI_BAR_HEIGHT,UI_WIDTH,UI_HEIGHT-UI_BAR_HEIGHT,KOS_SCREEN_PAPER);
    scene_pointer(busy);
    (void)gfx_pointer_show(state.x,state.y);
    (void)gfx_ports(&s->video);
    (void)kos_self(&s->desktop);
    s->kept=text_restore();
    s->place=1;
    leave();
}

/** A program needs the whole display and the mouse. The text comes back after
 * it if there is memory to keep it. The keys belong to them, so only the mouse is set anew. */
static int lend(const struct kos_pid *id)
{
    uint8_t up;
    int rc=mouse_notify(state.handle,0);
    (void)gfx_pointer_hide();
    text_save();
    gfx_close();
    KOS_SCREEN->place=0;
    while (!rc && KOS_SCREEN->away) {
        if (kos_alive(id)!=1) return 0;
        if (kos_wait_any(0,KOS_EV_CHILD|KOS_SCREEN_WAKE,KOS_FOREVER,0)<0) rc=-KOS_EIO;
    }
    if (!rc) rc=gfx_open();
    if (!rc) rc=gfx_set_mode(GFX_MODE_512x212_16);
    if (!rc) rc=scene_init();
    if (!rc) rc=settle(0,&up);
    if (rc) return rc;
    begin(0);
    return gfx_display_enable(1);
}

/**
 * Implementation walkthrough:
 * 1. The program gets keyboard and display on loan, so the wait without a
 *    keyboard is one for the mouse alone. Keys are read only for a menu.
 * 2. Hold the screen for one event, or as long as something covers the text.
 */
void terminal_run(int keys)
{
    struct kos_pid id;
    uint16_t status=0,cmd;
    uint8_t shown=0,waiting=1; /* the hourglass is there */
    uint16_t ticks;
    int rc;
    begin(1);
    rc=launch_text(&id);
    while (!rc) {
        /* Phase 1. */
        rc=kos_wait(&id,1,&status);
        if (rc!=-KOS_EAGAIN && rc!=-KOS_EHELD) break;
        if (KOS_SCREEN->away && !have) {
            waiting=0;
            rc=lend(&id);
            if (!rc) continue;
        } else rc=desk_look();
        if (rc<0) {
            (void)kos_kill(&id);
            break;
        }
        ticks=send();
        if (!KOS_SCREEN->menu) {
            uint16_t more=paste_more(keys);
            if (more<ticks) ticks=more;
        }
        if (waiting && !have) {
            /* Programs from the first builds of the SDK only set app. */
            if (KOS_SCREEN->begun || KOS_SCREEN->app || launch_late()) {
                waiting=0;
                hold();
                scene_pointer(0);
                leave();
            } else if (ticks>16) ticks=16;
        }
        if (KOS_SCREEN->call || (stopping && !shown && !menu_open())) {
            /* F10 in the program, or it does not answer. */
            if (!rc) {
                e.key=0;
                e.moved=e.pressed=e.released=e.wheel=0;
            }
            if (KOS_SCREEN->call && !shown && !menu_open()) e.key=KEY_F10;
            KOS_SCREEN->call=0;
            rc=1;
        } else if (KOS_SCREEN->news && !shown && !menu_open()) {
            hold();
            news();
            leave();
        }
        if (!rc) {
            rc=kos_wait_any(KOS_SCREEN->menu ? keys : 0,KOS_EV_INPUT|KOS_EV_CHILD|KOS_SCREEN_WAKE,
                            ticks,KOS_WAIT_WITH_POINTER);
            if (rc>0) rc=0;
        } else {
            /* Phase 2. */
            rc=0;
            hold();
            if (e.moved) (void)gfx_pointer_show(e.x,e.y);
            if (shown) {
                shown=panel_event(&e);
                if (shown==PANEL_STOP) {
                    if (stopping==SILENT) {
                        struct kos_pid owner=*(const struct kos_pid *)&KOS_SCREEN->owner;
                        (void)kos_kill(&owner);
                    } else launch_stop();
                }
                if (shown!=PANEL_STAYS) {
                    shown=stopping=0;
                    (void)timer_now(timer,&app.since);
                }
            } else {
                cmd=selecting ? MENU_PASS : menu_event(&e);
                if (cmd==DO_LEAVE) (void)kos_kill(&id);
                else if (cmd==DO_PASTE) paste_begin();
                else if (cmd && cmd<KV_COMMANDS_END) app.command=cmd;
                else if (cmd && cmd!=MENU_CONSUMED) (void)act(cmd);
                else if (cmd) ;
                else if (KOS_SCREEN->app & KOS_APP_MOUSE) mouse();
                else if (!text_select() && (e.pressed & MOUSE_RIGHT) && e.y>=KOS_SCREEN_BAR)
                    paste_begin();
            }
            if ((alert[0] || about || stopping) && !shown && !menu_open() && !selecting) {
                panel();
                about=0;
                shown=1;
            }
            KOS_SCREEN->menu=shown || menu_open() || selecting;
            if (!KOS_SCREEN->menu) leave();
        }
        if (rc) (void)kos_kill(&id);
    }
    KOS_SCREEN->place=KOS_SCREEN->menu=0;
    terminal=have=shift=0;
    text_drop();
    (void)check_menus(TEXT_APP,0);
    /* Reasons that went by. */
    work|=KOS_EV_CHILD|KOS_EV_DEATH;
    launch_ended(rc,status);
}
