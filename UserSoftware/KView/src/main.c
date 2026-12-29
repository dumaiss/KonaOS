/** KView owns the foreground session, directory views and command effects. */
#include "kos.h"
#include "kos/keyboard.h"
#include "kos/timer.h"
#include "kos/gfx.h"
#include "kos/app.h"
#include "kos/kres_konaos.h"
#include "scene.h"

#include "files.h"
#include "clients.h"
static const struct ui_item system_items[] = {
    {"About KView...",ABOUT,0}, {0,0,0}, {"Return to Shell",QUIT,0}
};
static const struct ui_item commands[] = {
    {"Open",OPEN,0}, {"Open in New Window",NEW,0}, {"Open Parent",UP,0},
    {"Refresh",RELOAD,0}, {"Show Path...",PATH,0}, {"Close",CLOSE,0},
    {"Open with Arguments",ARGS,0},
    {"Full / Restore",FULL,0}, {"Send to Back",BACK,0}, {"Clear Selection",CLEAR,0},
    {"List",LIST,0}, {"Icons",ICONS,0}, {"Select",SELECT,0},
    {"New Folder...",MKDIR,0}, {"Rename...",RENAME,0}, {"Copy File...",COPY,0},
    {"Delete...",DELETE,0}, {"Information",INFO,0}, {"Move unavailable",MOVE,1},
    {"Open on Desktop",START,0}
};
struct ui_item available[START-OPEN+1];
static const struct ui_heading bar[] = {
    {0,system_items,4,36,106,3}, {"File",available,40,36,134,7},
    {"View",available+7,76,36,106,5}, {"Actions",available+13,112,54,118,7}
};
static const struct ui_heading choose = {0,available+12,0,0,118,7};
static const struct ui_heading device = {0,available,0,0,126,2};
static struct ui_menu menu;
static uint8_t target;
uint8_t chosen, click;
/* One immutable request until EXEC returns, then the optional alert text. */
struct launch job;
#define can_open(v,n) ((n)!=NONE && (v)->entries[n].reserved)
static uint32_t when;
static int timer;
uint8_t work;
static const struct ui_rect button = {226, 124, 286, 136};

/** Find the lowest closed slot, or NONE when all folder slots are open. */
uint8_t free_slot(void)
{
    uint8_t i;
    for (i=0; i<FOLDERS; ++i)
        if (!desk.slot[i].open) return i;
    return NONE;
}

/** Find the topmost other open writable window, or NONE. */
uint8_t other_writable(uint8_t id)
{
    uint8_t i=desk.count;
    while (i--) {
        uint8_t w=desk.order[i];
        if (w!=id && IS_FOLDER(w) && desk.slot[w].open && view[w].path[1]=='f') return w;
    }
    return NONE;
}

/** A list is one column. The two icon grids use powers of two. */
uint8_t rowof(uint8_t step, uint8_t index)
{
    if (step==1) return index;
    return step==4 ? index>>2 : index>>3;
}

/** Clamp a row offset and synchronize the front track. */
void position(uint8_t id, int row)
{
    struct view *v=&view[id];
    uint8_t full=desk.slot[id].full;
    uint8_t total=rowof(v->step,v->count+v->step-1);
    v->rows=v->icons ? (full ? 6 : 3) : (full ? 20 : 9);
    if (row+v->rows>total) row=(int)total-v->rows;
    if (row<0) row=0;
    /* Offset changes repaint the previous selected tail only if it was
     * visible. Negative byte differences wrap outside the row range. */
    prior_row=v->selected-v->first;
    v->first=row*v->step;
    if (id==desk.front)
        ui_scroll_set(&thumb,desk.slot[id].bounds.top+20,full ? 172 : 69,
                      v->rows,total,row);
}

/** Derive enablement for the frozen target of a menu. */
static void options(uint8_t id, uint8_t n)
{
    struct view *v=&view[id];
    uint8_t no=!desk.slot[id].open;
    uint8_t writable,is_folder;
    if (!IS_FOLDER(id)) {
        /* A program's window can only be closed and sent to the back. */
        uint8_t i;
        for (i=0; i<=START-OPEN; ++i) available[i].disabled=1;
        disabled(CLOSE)=0;
        disabled(BACK)=desk.count<2;
        return;
    }
    writable=!no && v->path[1]=='f';
    is_folder=folder(v,n);
    disabled(SELECT)=0;
    disabled(OPEN)=!can_open(v,n);
    disabled(ARGS)=disabled(START)=n==NONE || !program(v->entries[n].reserved);
    disabled(NEW)=no || free_slot()==NONE || (n!=NONE && !is_folder);
    disabled(UP)=no || strrchr(v->path,'/')==v->path;
    disabled(RELOAD)=disabled(PATH)=disabled(CLOSE)=disabled(FULL)=no;
    disabled(BACK)=no || desk.count<2;
    disabled(CLEAR)=no || v->selected==NONE;
    disabled(LIST)=disabled(ICONS)=no;
    disabled(MKDIR)=!writable;
    disabled(INFO)=n==NONE;
    disabled(RENAME)=disabled(DELETE)=!writable || n==NONE;
    disabled(COPY)=n==NONE || is_folder || (!writable && other_writable(id)==NONE);
}

/** Use a single command path for direct keys and instantiated menu targets. */
static int dispatch(uint8_t cmd, uint8_t id)
{
    if (cmd==START) return client_start(id);
    if (cmd>=MKDIR && cmd<=INFO) return file_begin(cmd,id);
    return command(cmd,id);
}

/** Preserve the keyboard target until a context press overrides it. */
static void refresh(void)
{
    target=desk.front;
    chosen=desk.slot[target].open && IS_FOLDER(target) ? view[target].selected : NONE;
    options(target,chosen);
}

/** Visible cells use exactly the same spacing as the renderer. */
static uint8_t hit(uint8_t id, const struct ui_event *e)
{
    const struct ui_rect *r=&desk.slot[id].bounds;
    unsigned int x=e->x-r->left-2;
    uint8_t y=e->y-r->top-12,i=0;
    struct view *v=&view[id];
    if (v->icons) {
        while (x>=50) { x-=50; ++i; }
        if (i>=v->step) return NONE;
        while (y>=27) { y-=27; i+=v->step; }
        if (!y || y==17 || (y<17 ? x<10 || x>=42 : x<2)) return NONE;
    } else {
        while (y>=9) { y-=9; ++i; }
    }
    if (i>=capacity(v)) return NONE;
    i+=v->first;
    return i<v->count ? i : NONE;
}

/** The right-edge devices are picked only on the exposed desktop. */
static uint8_t disk(const struct ui_event *e)
{
    if (e->x>=448 && e->x<496) {
        if (volume[0] && e->y>=22 && e->y<48) return 0;
        if (volume[1] && e->y>=58 && e->y<84) return 1;
    }
    return NONE;
}

/** Keep the original directory or device frozen through popup closure. */
static const struct ui_heading *context(const struct ui_event *e)
{
    uint8_t part;
    target=ui_target(&desk,e->x,e->y);
    if (target==UI_DESKTOP) {
        chosen=disk(e);
        if (chosen==NONE) return bar;
        disabled(OPEN)=0;
        disabled(NEW)=free_slot()==NONE;
        return &device;
    }
    part=ui_part(&desk.slot[target],target==desk.front,e->x,e->y);
    if (part==UI_TITLE || part==UI_CLOSE || part==UI_FULL) return 0;
    chosen=part==UI_CONTENT && IS_FOLDER(target) ? hit(target,e) : NONE;
    options(target,chosen);
    return chosen!=NONE && disabled(OPEN) ? &choose : bar+1;
}

/** Clamp signed deltas before combining them with short row offsets. */
static int scroll(uint8_t id, int delta)
{
    struct view *v=&view[id];
    uint8_t old=v->first;
    if (delta>ITEMS) delta=ITEMS;
    if (delta< -ITEMS) delta=-ITEMS;
    position(id,rowof(v->step,old)-delta);
    return old==v->first ? 0 : scene_scroll(id);
}

/** Keep keyboard focus in front even after a background scroll. */
static int keyboard(int key)
{
    uint8_t id=desk.front;
    struct view *v=&view[id];
    int n=v->selected;
    if (!desk.slot[id].open) return 0;
    /* Keyboard order follows the contiguous File and View descriptors.
     * Path and Clear stay menu-only. */
    if (key>0 && key<128) {
        static const char keys[]="\rnpr waf\t li gecds b";
        const char *k;
        if (key==' ') return 0;
        if (key>='A' && key<='Z') key+=32;
        k=strchr(keys,key);
        if (k && !available[k-keys].disabled) return dispatch(OPEN+(k-keys),id);
        return 0;
    }
    if (!IS_FOLDER(id)) return 0;
    switch (key) {
    case KEY_PGUP: return scroll(id,v->rows);
    case KEY_PGDN: return scroll(id,-v->rows);
    case KEY_DOWN: n+=v->step; break;
    case KEY_UP: n-=v->step; break;
    case KEY_LEFT: --n; break;
    case KEY_RIGHT: ++n; break;
    default: return 0;
    }
    if (v->selected==NONE) n=v->first;
    if (n<0 || n>=v->count) return 0;
    if (n>=v->first && n<v->first+capacity(v)) return scene_select(n);
    {
        uint8_t old=v->selected-v->first;
        v->selected=n;
        position(id,rowof(v->step,n));
        prior_row=old;
    }
    return scene_scroll(id);
}

/** Finish capture without presenting the last sample to any other owner. */
static int title(const struct ui_event *e)
{
    uint32_t now=0;
    struct ui_rect old=desk.slot[desk.front].bounds;
    int rc;
    if (!desk.tracking) {
        rc=timer_now(timer,&now);
        if (rc<0) return rc;
    }
    rc=ui_title_event(&desk,e,now);
    if (!desk.tracking) menu.suppress=!e->present || e->buttons;
    if (rc==UI_FULL) return IS_FOLDER(desk.front) ? command(FULL,desk.front) : 0;
    if (rc==UI_MOVED) {
        work|=WORK_EVENTS;
        if (IS_FOLDER(desk.front)) position(desk.front,thumb.offset);
        return scene_move(&old);
    }
    return rc;
}

/** The captured thumb never changes selection or target. Release uses
 * the final position even if the pointer leaves the track. */
static int track(const struct ui_event *e)
{
    uint8_t id=desk.front,old=thumb.top;
    int step=ui_scroll_event(&thumb,e);
    if (step) return scroll(id,-step*view[id].rows);
    if (!thumb.tracking) {
        uint8_t first=view[id].first;
        menu.suppress=!e->present || e->buttons;
        position(id,thumb.offset);
        if (first!=view[id].first) return scene_scroll(id);
    }
    return old==thumb.top ? 0 : scene_thumb();
}

/**
 * Implementation walkthrough:
 * 1. Resolve the exposed device or pane without activating it on wheel.
 * 2. Give the whole press to depth, title, scroll or selection.
 * 3. Only a repeated actionable press in this same snapshot invokes Open.
 */
static int pointer(const struct ui_event *e)
{
    uint8_t id=ui_target(&desk,e->x,e->y),part,n,prior=click;
    uint32_t now;
    int rc;
    click=0;
    /* Phase 1. Desktop icons never intercept window content. */
    if (id==UI_DESKTOP) {
        chosen=disk(e);
        return (e->pressed&MOUSE_LEFT) && chosen!=NONE ? command(OPEN,id) : 0;
    }
    part=ui_part(&desk.slot[id],id==desk.front,e->x,e->y);
    /* A program's window shows no full box, so its place is title. */
    if (!IS_FOLDER(id) && part==UI_FULL) part=UI_TITLE;
    if (!e->pressed) return part==UI_CONTENT && IS_FOLDER(id) ? scroll(id,e->wheel) : 0;
    /* Phase 2. A rear press only activates the slot. */
    if (e->pressed&MOUSE_RIGHT) return command(BACK,id);
    if (!(e->pressed&MOUSE_LEFT)) return 0;
    if (id!=desk.front) return command(FOCUS,id);
    if (part==UI_TITLE) return title(e);
    desk.clicked=0;
    if (!IS_FOLDER(id)) return part==UI_CLOSE ? command(CLOSE,id) : 0;
    if (part==UI_CLOSE || part==UI_FULL) return command(part==UI_CLOSE ? CLOSE : FULL,id);
    if (part==UI_UP || part==UI_DOWN) return scroll(id,part==UI_UP ? 1 : -1);
    if (part==UI_TRACK) return track(e);
    if (part!=UI_CONTENT) return 0;
    /* Phase 3. Ordinary files only support selection. */
    n=hit(id,e);
    if (can_open(&view[id],n)) {
        rc=timer_now(timer,&now);
        if (rc<0) return rc;
        if (prior && n==view[id].selected && now-when<=19531UL)
            return command(OPEN,id);
        click=1;
        when=now;
    }
    return scene_select(n);
}

/** Refresh only stale volume slots once and leave their previews exhausted.
 * Clear selection before enumeration so the old contents cannot be opened. */
static int recover_media(void)
{
    uint8_t id, affected=preview_lost;
    int rc=scene_busy();
    preview_lost=0;
    for (id=0; !rc && id<FOLDERS; ++id)
        if (affected & (1<<id)) {
            view[id].selected=NONE;
            rc=load(id,1);
        }
    if (!rc) rc=scene_draw();
    for (id=0; id<FOLDERS; ++id)
        if (affected & (1<<id)) preview_next[id]=NONE;
    refresh();
    return rc ? rc : scene_pointer();
}

/** Sleep until input, or until noted work may be done now. Programs wake
 * the desktop by the same call. While a panel owns the pixels their work is
 * noted and stays for later. Return one for an event, zero for work or a
 * negative error. */
int desk_wait(struct mouse *state, struct ui_event *e, int keys, uint8_t busy)
{
    int rc;
    for (;;) {
        rc=ui_poll(state,e);
        if (rc || (work && !busy)) return rc;
        rc=kos_wait_any(keys,KOS_EV_INPUT|KOS_EV_CHILD|KOS_EV_DEATH|KV_REG|KV_MAIL|KV_SPACE,
                        KOS_FOREVER,KOS_WAIT_WITH_POINTER);
        if (rc<0) return rc;
        work|=rc&~KOS_EV_INPUT;
    }
}

/** Look once, for a desktop that is busy with previews. */
static int glance(void)
{
    int rc=kos_wait_any(0,KOS_EV_CHILD|KOS_EV_DEATH|KV_REG|KV_MAIL|KV_SPACE,KOS_POLL,0);
    if (rc>0) work|=rc;
    return rc;
}

/**
 * Implementation walkthrough:
 * 1. Establish a blanked session and persistent window state.
 * 2. Follow the hotspot then give captured interactions exclusive input.
 * 3. Dispatch once after restoration. Never expose a partial event.
 */
static int desktop(int keys, int mouse, uint8_t resume)
{
    static struct mouse state;
    static uint32_t repeat;
    static struct ui_event e;
    const struct ui_heading *ctx;
    uint8_t modal=0, wait_up=0;
    int cmd, rc;
    /* Phase 1. Input and scene records outlive every capture. */
    ui_keys_begin(keys);
    if (!resume) mouse_init(&state,mouse,UI_WIDTH,UI_HEIGHT);
    click=desk.clicked=0;
    memcpy(available,commands,sizeof commands);

    rc=gfx_set_mode(GFX_MODE_512x212_16);
    if (!rc) rc=ui_palette();
    if (!rc) rc=scene_init();
    if (!rc) {
        uint8_t i;
        for (i=0; !rc && i<FOLDERS; ++i)
            if (desk.slot[i].open) rc=load(i,resume);
    }
    refresh();
    if (!rc) rc=scene_draw();
    if (!rc) rc=ui_bar(&menu,bar,4);
    if (!rc && job.request[0]) { rc=about(0,job.request); modal=1; }
    if (!rc) rc=scene_pointer();
    if (!rc) rc=gfx_pointer_show(state.x,state.y);
    if (!rc) rc=gfx_wait();
    repeat=when;
    if (!rc && resume) {
        /* Discard input from the displaced display before enabling this one.
         * The timer rejects a held launch key even after an empty read. */
        uint8_t left=160;
        int key;
        while (left--) {
            key=keyboard_getc(keys);
            if (key==-KOS_EAGAIN) break;
            if (key<0) return key;
            if (key=='\r') {
                rc=timer_now(timer,&repeat);
                if (rc<0) return rc;
            }
        }
    }
    if (!rc) rc=gfx_display_enable(1);
    if (!rc && resume) {
        /* Consume edges, motion and wheel from the entire displaced and
         * blanked interval. A held button must go up before another press. */
        struct mouse_report last;
        rc=mouse_read(mouse,&last);
        if (rc<0) return rc;
        state.present=(last.flags&MOUSE_PRESENT)!=0;
        state.buttons=last.buttons;
        wait_up=!state.present || state.buttons;
    }
    while (!rc) {
        /* Phase 2. Idle unless a menu or title needs continuous tracking.
         * Serve programs only while nothing covers or drags the windows. */
        if (work && !modal && !menu.open && !desk.tracking && !thumb.tracking) {
            rc=clients_turn();
            refresh();
            if (rc) break;
            rc=ui_poll(&state,&e);
            if (!rc) continue;
        } else
        if (modal==3 && copy.stage) {
            rc=ui_poll(&state,&e);
            if (!rc) {
                rc=file_turn(&menu,0,timer);
                if (rc==FILES) rc=0;
                continue;
            }
        } else if (menu.open || desk.tracking || thumb.tracking) {
            rc=ui_poll(&state,&e);
            if (!rc) continue;
        } else if (!modal && (preview_lost || preview_next[0]!=NONE || preview_next[1]!=NONE ||
                              preview_next[2]!=NONE || preview_next[3]!=NONE)) {
            rc=ui_poll(&state,&e);
            if (rc>=0 && preview_lost) {
                rc=recover_media();
                continue;
            }
            if (!rc) {
                rc=glance();
                if (rc>=0) rc=preview_step();
                continue;
            }
        } else {
            rc=desk_wait(&state,&e,keys,modal);
            if (!rc) continue;
        }
        if (rc<0) return rc;
        rc=0;
        if (e.moved) {
            rc=gfx_pointer_show(e.x,e.y);
            if (rc<0) return rc;
        }
        /* A disconnected or held pointer cannot own the keyboard. Ignore
         * even a collapsed click on the first trusted all-up sample. */
        if (wait_up) {
            wait_up=!e.present || e.buttons;
            e.buttons=e.pressed=e.released=0;
            e.wheel=0;
        }
        if (resume && (e.key || e.pressed)) {
            if (e.key=='\r') {
                uint32_t now;
                rc=timer_now(timer,&now);
                if (rc<0) return rc;
                if (now-when<23438UL || now-repeat<3907UL) {
                    repeat=now;
                    continue;
                }
            }
            resume=0;
        }
        if (modal==3) {
            rc=file_turn(&menu,&e,timer);
            if (rc==FILES) rc=0;
            else {
                modal=0;
                wait_up|=!e.present || e.buttons || menu.suppress;
                menu.suppress=0;
                refresh();
            }
            continue;
        }
        if (modal==2) {
            if (!e.key) continue;
            rc=edit(e.key);
            if (rc==EDIT) rc=0;
            else {
                modal=0;
                /* Admit keyboard commands even while the pointer is absent. */
                wait_up|=!e.present || e.buttons;
                menu.suppress=0;
            }
            continue;
        }
        if (modal) {
            cmd=ui_dialog_event(&menu,&e,&button);
            if (cmd<0) return cmd;
            if (cmd) { rc=about(1,0); modal=0; }
            continue;
        }
        if (thumb.tracking) { rc=track(&e); continue; }
        if (desk.tracking) { rc=title(&e); continue; }
        ctx=0;
        /* A keyboard-opened menu always retains the front target. */
        if (!menu.open && e.present && (e.pressed & MOUSE_RIGHT) &&
            e.key!='m' && e.key!='M' && e.key!=KEY_ESC) ctx=context(&e);
        cmd=ui_menu_event(&menu,&e,ctx);
        if (cmd<0) return cmd;
        /* Phase 3. A new gesture cancels pending double-click recognition. */
        if (cmd!=UI_PASS || e.key || !e.present) desk.clicked=click=0;
        if (cmd==UI_CONSUMED) { if (!menu.open) refresh(); continue; }
        if (cmd==QUIT || (cmd==UI_PASS && e.key==KEY_ESC)) break;
        if (cmd==ABOUT || cmd==PATH) {
            rc=scene_busy();
            if (!rc) rc=about(0,cmd==ABOUT ? 0 : view[target].path);
            if (!rc) rc=scene_pointer();
            modal=1;
        } else if (cmd) rc=dispatch(cmd,menu.context ? target : desk.front);
        else if (e.key) rc=keyboard(e.key);
        else if (e.present && (e.pressed || e.wheel)) rc=pointer(&e);
        if (rc==EDIT) { rc=0; modal=2; }
        if (rc==ALERT) {
            rc=about(0,job.request);
            if (!rc) rc=scene_pointer();
            modal=1;
        }
        if (rc==FILES) {
            rc=0;
            modal=3;
            menu.suppress|=!e.present || e.buttons;
        }
        refresh();
    }
    return rc;
}

/**
 * Run one child at a time between independent VIDEO leases.
 *
 * Implementation walkthrough:
 * 1. Acquire before drawing. Only an explicit Open may leave a request.
 * 2. Post busy feedback, finish rendering and hide before surrendering VIDEO on every exit.
 * 3. Recheck the frozen path and kind, change CWD, execute once and
 *    restore the actual prior directory. A refused
 *    path uses the same reconstruction loop. Never retry a child.
 */
static int sessions(int keys,int mouse)
{
    uint8_t resume=0;
    for (;;) {
        uint16_t status=0;
        int rc,hide,error=0,restore=0;
        /* Phase 1. A failed acquire owns no drawable surface. */
        rc=gfx_open();
        if (rc) return rc;
        rc=desktop(keys,mouse,resume);
        if (copy.stage) copy_abort(rc);
        /* Phase 2. Allow one full scan of the wait pointer before hide. */
        if (rc==LAUNCH) {
            rc=timer_now(timer,&when);
            if (!rc) rc=gfx_wait();
            if (!rc) rc=gfx_wait_vblank();
            if (!rc) rc=gfx_wait_vblank();
            if (!rc) rc=LAUNCH;
        }
        hide=gfx_pointer_hide();
        gfx_close();
        if (rc!=LAUNCH) return rc;
        if (hide) return hide;
        /* Phase 3. No live activation crosses EXEC. Keep its outcome
         * independent of CWD restoration and never dispatch it again. */
        /* Keep the channel, release its notification claim for the
         * child. The next desktop POINTER wait reclaims it on every
         * return path, including a refused launch. */
        error=mouse_notify(mouse,0);
        link_away(1);
        if (!error) error=prepare();
        if (!error) {
            if (job.kind==APP_TILE) {
                struct app_extent image;
                error=app_resolve(job.request,&image);
                if (!error)
                    error=kos_exec_extent(job.request,job.args,image.base,image.length,
                                          &status,0,job.flags);
            } else error=kos_exec_options(job.request,job.args,&status,job.flags);
            restore=chdir(job.cwd);
        }
        link_away(0);
        /* A program with windows asks to run beside the desktop. */
        if (!error && status==KV_RESTART) {
            status=0;
            error=client_launch();
        }
        result(error,status,restore);
        resume=1;
    }
}

/**
 * Acquire channels in order and unwind only successful acquisitions.
 *
 * Implementation walkthrough:
 * 1. Bind both inputs before taking VIDEO. Leave the shell's terminal
 *    invitation untouched.
 * 2. Run under an exclusive lease, hide the pointer and relinquish VIDEO.
 * 3. Drop both input channels, including on setup or drawing failure.
 */
int main(void)
{
    /* Phase 1. No display operation is permitted on acquisition failure. */
    int keyboard = keyboard_open();
    int mouse;
    int rc;

    if (keyboard < 0) return keyboard;
    mouse = mouse_open();
    if (mouse < 0) {
        (void)keyboard_close(keyboard);
        return mouse;
    }
    /* Phase 2. Closing waits for submitted work and displaces the terminal. */
    kres_install(&kres_io_konaos_read,0);
    /* Without the page KView still browses. Another desktop may own it. */
    (void)link_open(UI_WIDTH,UI_HEIGHT);
    timer = timer_open();
    rc = timer < 0 ? timer : sessions(keyboard,mouse);
    /* Phase 3. The shell reacquires its own display and input. */
    if (timer >= 0) (void)unbind((unsigned char)timer);
    (void)unbind((unsigned char)mouse);
    (void)keyboard_close(keyboard);
    return rc;
}
