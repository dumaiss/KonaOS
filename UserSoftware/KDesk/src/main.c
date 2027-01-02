/** The one loop of the desktop. */
#include "act.h"
#include "kos/keyboard.h"
#include "kos/screen.h"

uint8_t work;
struct mouse state;
struct ui_event e;
uint8_t about;
uint8_t held;
static uint8_t stirred; /* the mouse did something during long work */

/** Called from long drawing. Clicks stay in state until the next poll. */
void follow(void)
{
    if (mouse_track(&state)<=0) return;
    stirred=1;
    (void)gfx_pointer_show(state.x,state.y);
}

/** Take what keyboard and mouse have, and what follow has seen. Return one
 * for a new event. A key does not wait for the mouse, which takes 9 ms. */
int desk_poll(void)
{
    int x=e.x,y=e.y,key=0,changed=0;
    /* In a terminal the keys belong to the program, except for a menu. */
    if (!terminal || KOS_SCREEN->menu) key=input_next();
    if (key<0) return key;
    if (!key) changed=mouse_track(&state);
    if (changed<0) return changed;
    if (!key && !changed && !stirred) return 0;
    stirred=0;
    e.key=key;
    e.x=state.x;
    e.y=state.y;
    e.moved=x!=e.x || y!=e.y;
    e.present=state.present;
    e.pressed=state.pressed;
    e.buttons=state.buttons;
    e.released=state.released | ((held|e.pressed) & ~e.buttons);
    e.wheel=state.wheel;
    state.pressed=state.released=0;
    state.wheel=0;
    held=e.buttons;
    return 1;
}

/** desk_poll before a wait. One report holds all motion since the last, and
 * the wait sees what came after it. So do not ask again right after a mouse
 * event: an old IOC takes 6 ms for it. A key can have more parts. */
int desk_look(void)
{
    static uint8_t asked;
    int rc;
    if (asked && !stirred) {
        asked=0;
        return 0;
    }
    rc=desk_poll();
    asked=rc>0 && !e.key;
    return rc;
}

/** Look at what programs have sent, without sleeping. Input that never ends
 * must not hide it. */
static void collect(void)
{
    int more=kos_wait_any(0,KOS_EV_CHILD|KOS_EV_DEATH|KV_REG|KV_MAIL|KV_SPACE,KOS_POLL,0);
    if (more>0) work|=more;
}

/** The program gets the keys that were only shown. */
static void echo_end(void)
{
    if (!echo_hold) return;
    echo_hold=0;
    work|=WORK_EVENTS;
}

/** Sleep until input, or until noted work may be done now. Programs wake
 * the desktop by the same call. Return one for an event, zero for work or
 * the next repeat, or a negative error. */
int desk_wait(int keys, uint8_t busy)
{
    int rc;
    for (;;) {
        rc=desk_look();
        if (rc>0 && !e.key) echo_end();
        if (rc>0 && !busy && !(e.key && echo_room)) collect();
        if (rc || (work && !busy)) return rc;
        rc=kos_wait_any(keys,KOS_EV_INPUT|KOS_EV_CHILD|KOS_EV_DEATH|KV_REG|KV_MAIL|KV_SPACE,
                        keys_wait ? 2u : echo_hold ? ECHO_PAUSE : busy ? KOS_FOREVER :
                        starting && input_delay==KOS_FOREVER ? 160u : input_delay,KOS_WAIT_WITH_POINTER);
        if (rc<0) return rc;
        if (starting) launch_tick();
        if (keys_wait) rc&=~KOS_EV_TIMEOUT;
        work|=rc&~(KOS_EV_INPUT|KOS_EV_TIMEOUT);
        if (rc & KOS_EV_TIMEOUT) {
            echo_end();
            input_repeat();
            return 0;
        }
        /* A waiting program comes before the next look at the mouse. */
        if (work && !busy) return 0;
    }
}

/**
 * Implementation walkthrough:
 * 1. Build the whole picture before the display is switched on.
 * 2. Serve programs whenever nothing covers or drags the windows. A held
 *    button of a widget does not stop them.
 * 3. One owner for each event: panel, title, held widget, menu, then the
 *    shortcuts of the desktop and the window in front.
 */
int session(int keys, uint8_t resume)
{
    uint8_t wait_up=0,shown=0;
    uint16_t cmd;
    int rc;
    /* Phase 1. */
    ui_keys_begin(keys);
    desk.clicked=0;
    desk.tracking=desk.outline=0;
    input_held=stirred=about=stopping=0;
    e.x=state.x;
    e.y=state.y;
    input_delay=KOS_FOREVER;
    pressed_window=NONE;
    rc=gfx_set_mode(GFX_MODE_512x212_16);
    if (!rc) rc=scene_init();
    launch_scan();
    scene_draw();
    bar_draw();
    if (!rc) rc=draw_error();
    scene_pointer(starting);
    if (!rc) rc=gfx_pointer_show(state.x,state.y);
    if (!rc && resume) rc=settle(keys,&wait_up);
    if (!rc) rc=gfx_wait();
    if (!rc) rc=gfx_display_enable(1);
    browser_start();
    while (!rc) {
        if ((alert[0] || about || stopping) && !shown && !menu_open() && !desk.tracking) {
            panel();
            about=0;
            shown=1;
        }
        if (bar_stale && !shown && !menu_open() && !desk.tracking) {
            bar_update();
            bar_stale=0;
        }
        if (popup_due) {
            if (!shown && !menu_open() && !desk.tracking) menu_popup();
            popup_due=0;
        }
        /* Phase 2. */
        rc=draw_error();
        if (rc) break;
        if (work && !shown && !menu_open() && !desk.tracking) {
            collect();
            clients_turn();
            if (launch_due) {
                scene_pointer(1);
                rc=launch_go();
                if (rc) break;
                scene_pointer(starting);
            }
            rc=draw_error();
            if (rc) break;
            rc=desk_poll();
        } else if (unnamed && !shown && !menu_open() && !desk.tracking) {
            launch_name();
            rc=desk_poll();
        } else rc=desk_wait(keys,shown || menu_open() || desk.tracking);
        if (rc<0) return rc;
        if (!rc) continue;
        rc=0;
        if (e.moved) {
            rc=gfx_pointer_show(e.x,e.y);
            if (rc<0) return rc;
        }
        if (wait_up) {
            wait_up=!e.present || e.buttons;
            e.buttons=e.pressed=e.released=0;
            e.wheel=0;
        }
        /* Phase 3. */
        if (shown) {
            shown=panel_event(&e);
            if (shown==PANEL_STOP) {
                if (stopping==LEAVING) break;
                launch_stop();
            }
            if (shown!=PANEL_STAYS) shown=stopping=0;
            continue;
        }
        if (desk.tracking) {
            tracking();
            continue;
        }
        if (input_held) {
            input_drag(&e);
            if (!e.key || e.key==KEY_ESC) continue;
            e.pressed=e.released=0;
        }
        cmd=menu_event(&e);
        if (cmd==MENU_CONSUMED) continue;
        if (cmd==DO_QUIT || (cmd==MENU_PASS && e.key==KEY_ESC && !desk.count)) {
            if (may_leave()) break;
        } else if (cmd) {
            if (cmd>=DO_START) scene_pointer(1);
            rc=act(cmd);
            if (cmd>=DO_START && rc!=LAUNCH) scene_pointer(starting);
        } else if (e.key) {
            desk.clicked=0;
            if (echo_room && echo(e.key)) ;
            else if (e.key==KEY_F6) rc=act(DO_NEXT);
            else if (e.key==CTRL_W) rc=act(DO_CLOSE);
            else if (e.key==CTRL_R) rc=act(DO_FULL);
            else if (desk.count && e.key<27 && input_clip(desk.front,e.key)) ;
            else if ((cmd=menu_key(e.key))!=0) rc=act(cmd);
            else if (desk.count) input_key(desk.front,e.key);
        } else if (e.present && (e.pressed || e.wheel)) rc=pointer();
    }
    return rc;
}
