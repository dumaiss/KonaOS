/** What presses and commands do to windows. */
#include "act.h"
#include "kos/timer.h"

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
void tracking(void)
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
int act(uint16_t command)
{
    uint8_t i=desk.front;
    if (command>=DO_STOP) {
        stopping=command-DO_STOP+1;
        return 0;
    }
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
    if (command==DO_FILES) browser_open(0);
    if (command==DO_SETTINGS) {
        i=launch_settings();
        if (i<WINDOWS) raise(i);
        else scene_pointer(starting);
        return 0;
    }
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

/** The menu of what is under the pointer. A window behind comes forward
 * first. A row is selected, so that the menu is about it. */
static int context(uint8_t i)
{
    int rc=0;
    if (e.y<UI_BAR_HEIGHT) return 0;
    popup_widget=POPUP_CUP;
    if (i!=NONE) {
        if (i!=desk.front) rc=act(DO_WINDOW+i);
        if (i!=desk.front) return rc; /* a modal one is above it */
        popup_widget=POPUP_WINDOW;
    }
    popup_due=POPUP_POINTER;
    if (i!=NONE && part(i)==AT_CONTENTS) {
        popup_widget=POPUP_PROGRAM;
        input_press(i,&e);
    }
    desk.clicked=0;
    return rc;
}

/** Depth first: a press on a window behind only brings it forward. */
int pointer(void)
{
    uint8_t i=window_at(e.x,e.y),at;
    uint32_t now=0;
    if (e.pressed & MOUSE_MIDDLE) return act(DO_NEXT);
    if (e.pressed & MOUSE_RIGHT) return context(i);
    if (i==NONE) {
        if (e.pressed & MOUSE_LEFT) {
            i=scene_icon(e.x,e.y);
            if (i!=NONE) browser_open(i);
        }
        return 0;
    }
    if (!e.pressed) {
        if (e.wheel) input_wheel(i,&e);
        return 0;
    }
    if (i!=desk.front) return act(DO_WINDOW+i);
    at=part(i);
    if (at==AT_CONTENTS) input_press(i,&e);
    else if (at==AT_TITLE) {
        (void)timer_now(timer,&now);
        return track_title(&e,now)==TRACK_TWICE ? act(DO_FULL) : 0;
    } else (void)act(at==AT_BOX ? DO_CLOSE : DO_FULL);
    desk.clicked=0;
    return 0;
}

uint8_t may_leave(void)
{
    uint8_t k=BESIDE;
    while (k--) if (started[k].name[0]) { stopping=LEAVING; return 0; }
    return 1;
}

