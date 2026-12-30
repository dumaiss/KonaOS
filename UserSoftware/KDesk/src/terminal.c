/** Text programs below the menu bar. The program draws its text itself, and
 * the desktop the bar, its menus and the pointer. A lock in common memory
 * keeps them apart, see kos/screen.h. */
#include "act.h"
#include "kos/screen_lock.h"

uint8_t terminal;
static uint8_t have; /* the lock */
static uint8_t rough; /* scroll without waiting for the beam */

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

/** The bar on an empty text area. Row 0 begins at a multiple of 8. */
static void begin(void)
{
    struct kos_screen *s=(struct kos_screen *)KOS_SCREEN_BASE;
    memset(s,0,sizeof *s);
    s->smooth=!rough;
    s->origin=16;
    s->want=1;
    terminal=have=1;
    shift=16-KOS_SCREEN_BAR;
    (void)gfx_set_origin(shift);
    bar_draw();
    fill(0,UI_BAR_HEIGHT,UI_WIDTH,UI_HEIGHT-UI_BAR_HEIGHT,KOS_SCREEN_PAPER);
    scene_pointer(0);
    (void)gfx_pointer_show(state.x,state.y);
    (void)gfx_ports(&s->video);
    (void)kos_self(&s->desktop);
    s->place=1;
    leave();
}

/** A program needs the whole display and the mouse. Its launcher clears away
 * after it. The keys belong to them, so only the mouse is set anew. */
static int lend(const struct kos_pid *id)
{
    uint8_t up;
    int rc=mouse_notify(state.handle,0);
    (void)gfx_pointer_hide();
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
    begin();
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
    uint8_t shown=0;
    int rc;
    begin();
    rc=launch_text(&id);
    while (!rc) {
        /* Phase 1. */
        rc=kos_wait(&id,1,&status);
        if (rc!=-KOS_EAGAIN && rc!=-KOS_EHELD) break;
        if (KOS_SCREEN->away && !have) {
            rc=lend(&id);
            if (!rc) continue;
        } else rc=desk_poll();
        if (!rc) rc=kos_wait_any(KOS_SCREEN->menu ? keys : 0,KOS_EV_INPUT|KOS_EV_CHILD|KOS_SCREEN_WAKE,
                                 KOS_FOREVER,KOS_WAIT_WITH_POINTER)<0 ? -KOS_EIO : 0;
        else if (rc>0) {
            /* Phase 2. */
            rc=0;
            hold();
            if (e.moved) (void)gfx_pointer_show(e.x,e.y);
            if (shown) {
                shown=panel_event(&e);
                if (shown==PANEL_STOP) launch_stop();
                if (shown!=PANEL_STAYS) shown=stopping=0;
            } else {
                cmd=menu_event(&e);
                if (cmd==DO_LEAVE) (void)kos_kill(&id);
                else if (cmd==DO_SMOOTH) KOS_SCREEN->smooth=!(rough^=1);
                else if (cmd && cmd!=MENU_CONSUMED) (void)act(cmd);
            }
            if ((alert[0] || about || stopping) && !shown && !menu_open()) {
                panel();
                about=0;
                shown=1;
            }
            KOS_SCREEN->menu=shown || menu_open();
            if (!KOS_SCREEN->menu) leave();
        }
        if (rc) (void)kos_kill(&id);
    }
    KOS_SCREEN->place=KOS_SCREEN->menu=0;
    terminal=have=shift=0;
    /* Reasons that went by. */
    work|=KOS_EV_CHILD|KOS_EV_DEATH;
    launch_ended(rc);
}
