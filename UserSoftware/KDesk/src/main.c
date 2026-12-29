/** The desktop: its session on the screen and its one loop. */
#include "desk.h"
#include "kos/keyboard.h"
#include "kos/timer.h"
#include "kos/kres_konaos.h"
#include "zones.h"

#define CTRL_W 23

int timer;
uint8_t work;
static struct mouse state;
static struct ui_event e;
static struct ui_menu menu;
static uint8_t stirred,held; /* the mouse did something during long work */

/** Called from long drawing. Clicks stay in state until the next poll. */
void follow(void)
{
    if (mouse_track(&state)<=0) return;
    stirred=1;
    (void)gfx_pointer_show(state.x,state.y);
}

/** Like ui_poll, but without losing what follow has seen. */
static int poll(void)
{
    int rc=ui_poll(&state,&e);
    if (rc<0) return rc;
    if (!rc) {
        if (!stirred) return 0;
        e.key=0;
        e.x=state.x;
        e.y=state.y;
        e.present=state.present;
        e.pressed=state.pressed;
        e.buttons=state.buttons;
        e.released=state.released;
        e.wheel=state.wheel;
        state.pressed=state.released=0;
        state.wheel=0;
    }
    if (stirred) {
        e.moved=1;
        e.released|=(held|e.pressed) & ~e.buttons;
        stirred=0;
    }
    held=e.buttons;
    return 1;
}

/** Sleep until input, or until noted work may be done now. Programs wake
 * the desktop by the same call. Return one for an event, zero for work or
 * the next repeat, or a negative error. */
int desk_wait(int keys, uint8_t busy)
{
    int rc;
    for (;;) {
        rc=poll();
        if (rc || (work && !busy)) return rc;
        rc=kos_wait_any(keys,KOS_EV_INPUT|KOS_EV_CHILD|KOS_EV_DEATH|KV_REG|KV_MAIL|KV_SPACE,
                        busy ? KOS_FOREVER : input_delay,KOS_WAIT_WITH_POINTER);
        if (rc<0) return rc;
        work|=rc&~(KOS_EV_INPUT|KOS_EV_TIMEOUT);
        if (rc & KOS_EV_TIMEOUT) {
            input_repeat();
            return 0;
        }
        /* A waiting program comes before the next look at the mouse. */
        if (work && !busy) return 0;
    }
}

/** Parts of a window. The box is there only in front. */
enum { AT_TITLE, AT_BOX, AT_CONTENTS };
static uint8_t part(uint8_t i)
{
    const struct ui_rect *r=&desk.slot[i].bounds;
    int x=e.x-r->left,y=e.y-r->top;
    if (y>=TITLE_HEIGHT) return AT_CONTENTS;
    return i==desk.front && x>=8 && x<28 && y>=1 && y<11 ? AT_BOX : AT_TITLE;
}

/** Follow a title until it is released. */
static int drag_title(void)
{
    struct ui_rect old=desk.slot[desk.front].bounds;
    uint32_t now=0;
    int rc;
    if (!desk.tracking) (void)timer_now(timer,&now);
    rc=ui_title_event(&desk,&e,now);
    if (!desk.tracking) menu.suppress=!e.present || e.buttons;
    if (rc==UI_MOVED) {
        work|=WORK_EVENTS;
        scene_move(&old);
    }
    return rc<0 ? rc : 0;
}

/** Depth first: a press on a window behind only brings it forward. */
static int pointer(void)
{
    uint8_t i=ui_target(&desk,e.x,e.y),at;
    if (i==UI_DESKTOP) return 0;
    if (!e.pressed) {
        if (e.wheel) input_wheel(i,&e);
        return 0;
    }
    if (i!=desk.front) {
        scene_raise(i);
        work|=WORK_EVENTS;
        return 0;
    }
    at=part(i);
    if (at==AT_CONTENTS) input_press(i,&e);
    else if (!(e.pressed & MOUSE_LEFT)) return 0;
    else if (at==AT_TITLE) return drag_title();
    else {
        window[i].close=1;
        work|=WORK_EVENTS;
    }
    desk.clicked=0;
    return 0;
}

static int act(uint8_t command)
{
    uint8_t i=desk.front;
    if (command>=START) return launch(command-START);
    if (command==REFRESH) {
        launch_scan();
        return 0;
    }
    if (!desk.count) return 0;
    if (command==CLOSE) window[i].close=1;
    else if (desk.count>1) {
        input_drop(i);
        if (command==NEXT) scene_raise(desk.order[0]);
        else scene_back(0);
    }
    work|=WORK_EVENTS;
    return 0;
}

/** After another program had the screen: drop its last keys and wait until
 * the mouse is released. */
static int settle(int keys, uint8_t *wait_up)
{
    struct mouse_report last;
    uint8_t left=160;
    int rc;
    while (left--) {
        rc=keyboard_getc(keys);
        if (rc==-KOS_EAGAIN) break;
        if (rc<0) return rc;
    }
    rc=mouse_read(state.handle,&last);
    if (rc<0) return rc;
    state.present=(last.flags & MOUSE_PRESENT)!=0;
    state.buttons=held=last.buttons;
    *wait_up=!state.present || state.buttons;
    return 0;
}

/**
 * Implementation walkthrough:
 * 1. Build the whole picture before the display is switched on.
 * 2. Serve programs whenever nothing covers or drags the windows. A held
 *    button of a widget does not stop them.
 * 3. One owner for each event: panel, title, held widget, menu, then the
 *    shortcuts of the desktop and the window in front.
 */
static int desktop(int keys, uint8_t resume)
{
    uint8_t wait_up=0,shown=0;
    int rc,key,cmd;
    /* Phase 1. */
    ui_keys_begin(keys);
    desk.clicked=0;
    input_held=stirred=0;
    input_delay=KOS_FOREVER;
    pressed_window=NONE;
    rc=gfx_set_mode(GFX_MODE_512x212_16);
    if (!rc) rc=scene_init();
    launch_options();
    launch_scan();
    scene_draw();
    if (!rc) rc=draw_error();
    if (!rc) rc=ui_bar(&menu,menus,3);
    scene_pointer(0);
    if (!rc) rc=gfx_pointer_show(state.x,state.y);
    if (!rc && resume) rc=settle(keys,&wait_up);
    if (!rc) rc=gfx_wait();
    if (!rc) rc=gfx_display_enable(1);
    while (!rc) {
        if (alert[0] && !shown) {
            rc=panel(0);
            shown=1;
            if (rc) break;
        }
        /* Phase 2. */
        if (work && !shown && !menu.open && !desk.tracking) {
            clients_turn();
            launch_options();
            rc=draw_error();
            if (rc) break;
            rc=poll();
        } else rc=desk_wait(keys,shown || menu.open || desk.tracking);
        if (rc<0) return rc;
        if (!rc) {
            rc=draw_error();
            continue;
        }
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
            cmd=ui_dialog_event(&menu,&e,&panel_button);
            if (cmd<0) return cmd;
            if (cmd) {
                rc=panel(1);
                shown=0;
            }
            continue;
        }
        if (desk.tracking) {
            rc=drag_title();
            if (!rc) rc=draw_error();
            continue;
        }
        if (input_held) {
            input_drag(&e);
            rc=draw_error();
            if (!e.key || e.key==KEY_ESC) continue;
            e.pressed=e.released=0;
        }
        /* The library opens the menu with the letter m. That belongs to the
         * programs here, and F10 takes its place. */
        key=e.key;
        if (!menu.open) {
            if (key==KEY_F10) e.key='m';
            else if (key=='m' || key=='M') e.key=0;
        }
        cmd=ui_menu_event(&menu,&e,0);
        if (cmd<0) return cmd;
        e.key=key;
        if (cmd==UI_CONSUMED) continue;
        if (cmd==QUIT) break;
        if (cmd==ABOUT) {
            rc=panel(0);
            shown=1;
            continue;
        }
        if (cmd) {
            if (cmd>=START) scene_pointer(1);
            rc=act(cmd);
            if (rc!=LAUNCH) scene_pointer(0);
        } else if (key) {
            desk.clicked=0;
            if (key==KEY_F6) rc=act(NEXT);
            else if (key==CTRL_W) rc=act(CLOSE);
            else if (desk.count) input_key(desk.front,key);
            else if (key==KEY_ESC) break;
        } else if (e.present && (e.pressed || e.wheel)) rc=pointer();
        launch_options();
        if (!rc) rc=draw_error();
    }
    return rc;
}

/** Give the screen away and take it back, until the user leaves. */
static int sessions(int keys, int mouse)
{
    uint8_t resume=0;
    int rc;
    for (;;) {
        rc=gfx_open();
        if (rc) return rc;
        rc=desktop(keys,resume);
        (void)gfx_pointer_hide();
        gfx_close();
        if (rc!=LAUNCH) return rc;
        /* The child needs the pointer. The next wait claims it again. */
        rc=mouse_notify(mouse,0);
        if (rc<0) return rc;
        link_away(1);
        launch_run();
        link_away(0);
        resume=1;
    }
}

int main(void)
{
    int keyboard=keyboard_open(),mouse,rc;
    if (keyboard<0) return keyboard;
    mouse=mouse_open();
    if (mouse<0) {
        (void)keyboard_close(keyboard);
        return mouse;
    }
    kres_install(&kres_io_konaos_read,0);
    mouse_init(&state,mouse,UI_WIDTH,UI_HEIGHT);
    /* Another desktop may own the page. Then this one has no programs. */
    (void)link_open(ZONE_PAGE,UI_WIDTH,UI_HEIGHT);
    timer=timer_open();
    rc=timer<0 ? timer : sessions(keyboard,mouse);
    if (timer>=0) (void)unbind((unsigned char)timer);
    (void)unbind((unsigned char)mouse);
    (void)keyboard_close(keyboard);
    return rc;
}
