/** Start and end of the desktop, and giving the screen away. None of this runs
 * often, so it is not resident. */
#include "act.h"
#include "kos/keyboard.h"
#include "kos/timer.h"
#include "kos/kres_konaos.h"
#include "zones.h"
#include "kos/clip.h"

int timer;
int clip_page;

/** Publish the empty clipboard, or use that of a desktop around this one.
 * block is still all zero. */
static void clip_begin(void)
{
    uint8_t i;
    clip_page=xopen(CLIP_NAME);
    if (clip_page>=0) return;
    clip_page=xalloc(8192,0);
    if (clip_page<0) return;
    for (i=0; i<16; ++i) (void)xwrite(clip_page,(uint16_t)i<<9,block,512);
    (void)xwrite(clip_page,0,"KC01",4);
    if (!xpublish(CLIP_NAME,clip_page)) return;
    (void)xfree(clip_page);
    clip_page=-1;
}

/** After another program had the screen: drop its last keys, unless keys is
 * zero, and wait until the mouse is released. */
int settle(int keys, uint8_t *wait_up)
{
    struct mouse_report last;
    uint8_t left=160;
    int rc;
    while (keys && left--) {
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

/** Give the screen away and take it back, until the user leaves. */
static int sessions(int keys, int mouse)
{
    uint8_t resume=0,below;
    int rc;
    for (;;) {
        rc=gfx_open();
        if (rc) return rc;
        rc=session(keys,resume);
        below=rc==LAUNCH && launch_below();
        if (below) {
            link_away(1);
            terminal_run(keys);
            link_away(0);
            resume=1;
        }
        (void)gfx_pointer_hide();
        gfx_close();
        if (rc!=LAUNCH) return rc;
        if (below) continue;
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
    clip_begin();
    timer=timer_open();
    rc=timer<0 ? timer : sessions(keyboard,mouse);
    if (timer>=0) (void)unbind((unsigned char)timer);
    (void)unbind((unsigned char)mouse);
    (void)keyboard_close(keyboard);
    return rc;
}
