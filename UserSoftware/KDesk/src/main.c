/** The desktop: its session on the screen and its one loop. */
#include "desk.h"
#include "kos/keyboard.h"
#include "kos/timer.h"
#include "kos/kres_konaos.h"
#include "zones.h"

int timer;
uint8_t work;
static struct mouse state;
static struct ui_event e;
static uint8_t about; /* show the panel without an alert */
static uint8_t stirred,held; /* the mouse did something during long work */

/** Called from long drawing. Clicks stay in state until the next poll. */
void follow(void)
{
    if (mouse_track(&state)<=0) return;
    stirred=1;
    (void)gfx_pointer_show(state.x,state.y);
}

/** Take what mouse and keyboard have, and what follow has seen. Return one
 * for a new event. */
int desk_poll(void)
{
    int x=e.x,y=e.y,key,changed=mouse_track(&state);
    if (changed<0) return changed;
    key=ui_key_poll();
    if (key<0) return key;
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

/** Sleep until input, or until noted work may be done now. Programs wake
 * the desktop by the same call. Return one for an event, zero for work or
 * the next repeat, or a negative error. */
int desk_wait(int keys, uint8_t busy)
{
    int rc;
    for (;;) {
        rc=desk_poll();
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

/** Parts of a window. The boxes are there only in front. */
enum { AT_TITLE, AT_BOX, AT_ZOOM, AT_CONTENTS };
static uint8_t part(uint8_t i)
{
    const struct ui_rect *r=&desk.slot[i].bounds;
    int x=e.x-r->left,y=e.y-r->top,right=r->right-e.x;
    if (desk.slot[i].full || y>=TITLE_HEIGHT) return AT_CONTENTS;
    if ((window[i].flags & KV_DIALOG) || y<1 || y>=11) return AT_TITLE;
    if (x>=8 && x<28) return AT_BOX;
    return right>8 && right<=28 && (window[i].flags & KV_SIZABLE) ? AT_ZOOM : AT_TITLE;
}

/** Bring window i to the front. */
static void raise(uint8_t i)
{
    input_drop(desk.front);
    scene_raise(i);
}

/** Follow an outline. */
static void tracking(void)
{
    struct ui_rect old=desk.slot[desk.front].bounds;
    uint8_t mode=desk.tracking;
    if (track_event(&e)==TRACK_DONE) {
        if (mode==TRACK_SIZE) scene_size(&old);
        else scene_move(&old);
        work|=WORK_EVENTS;
    }
    if (!desk.tracking) menu_suppress=!e.present || e.buttons;
}

/** Commands of the menus, their keys and the boxes. */
static int act(uint16_t command)
{
    uint8_t i=desk.front;
    if (command>=DO_START) return launch(command-DO_START);
    work|=WORK_EVENTS;
    if (command<KV_COMMANDS_END) {
        client_note(i,KV_MENU,0,0,command,0);
        return 0;
    }
    if (command>=DO_WINDOW) {
        raise(command-DO_WINDOW);
        return 0;
    }
    if (command==DO_RESCAN) launch_scan();
    if (command==DO_ABOUT) about=1;
    if (!desk.count) return 0;
    switch (command) {
    case DO_CLOSE: window[i].close=1; break;
    case DO_NEXT:
        if (desk.count>1) raise(desk.order[0]);
        break;
    case DO_FULL:
        if (!(window[i].flags & KV_SIZABLE)) break;
        input_drop(i);
        scene_full();
        break;
    case DO_MINIMIZE:
        if (window[i].flags & KV_DIALOG) break;
        input_drop(i);
        window[i].minimized=window[i].tell_size=1;
        scene_back(1);
        break;
    case DO_MOVE: track_start(TRACK_MOVE,&e); break;
    case DO_SIZE: track_start(TRACK_SIZE,&e); break;
    }
    return 0;
}

/** Depth first: a press on a window behind only brings it forward. */
static int pointer(void)
{
    uint8_t i=window_at(e.x,e.y),at;
    uint32_t now=0;
    if (i==NONE) return 0;
    if (!e.pressed) {
        if (e.wheel) input_wheel(i,&e);
        return 0;
    }
    if (i!=desk.front) return act(DO_WINDOW+i);
    at=part(i);
    if (at==AT_CONTENTS) input_press(i,&e);
    else if (!(e.pressed & MOUSE_LEFT)) return 0;
    else if (at==AT_TITLE) {
        (void)timer_now(timer,&now);
        return track_title(&e,now)==TRACK_TWICE ? act(DO_FULL) : 0;
    } else (void)act(at==AT_BOX ? DO_CLOSE : DO_FULL);
    desk.clicked=0;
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
static int session(int keys, uint8_t resume)
{
    uint8_t wait_up=0,shown=0;
    uint16_t cmd;
    int rc;
    /* Phase 1. */
    ui_keys_begin(keys);
    desk.clicked=0;
    desk.tracking=desk.outline=0;
    input_held=stirred=about=0;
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
    scene_pointer(0);
    if (!rc) rc=gfx_pointer_show(state.x,state.y);
    if (!rc && resume) rc=settle(keys,&wait_up);
    if (!rc) rc=gfx_wait();
    if (!rc) rc=gfx_display_enable(1);
    while (!rc) {
        if ((alert[0] || about) && !shown && !menu_open() && !desk.tracking) {
            panel();
            about=0;
            shown=1;
        }
        if (bar_stale && !shown && !menu_open() && !desk.tracking) {
            bar_update();
            bar_stale=0;
        }
        /* Phase 2. */
        rc=draw_error();
        if (rc) break;
        if (work && !shown && !menu_open() && !desk.tracking) {
            clients_turn();
            rc=draw_error();
            if (rc) break;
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
            if (panel_event(&e)) shown=0;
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
        if (cmd==DO_QUIT) break;
        if (cmd) {
            if (cmd>=DO_START) scene_pointer(1);
            rc=act(cmd);
            if (cmd>=DO_START && rc!=LAUNCH) scene_pointer(0);
        } else if (e.key) {
            desk.clicked=0;
            if (e.key==KEY_F6) rc=act(DO_NEXT);
            else if (e.key==CTRL_W) rc=act(DO_CLOSE);
            else if (e.key==CTRL_R) rc=act(DO_FULL);
            else if ((cmd=menu_key(e.key))!=0) rc=act(cmd);
            else if (desk.count) input_key(desk.front,e.key);
            else if (e.key==KEY_ESC) break;
        } else if (e.present && (e.pressed || e.wheel)) rc=pointer();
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
        rc=session(keys,resume);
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
