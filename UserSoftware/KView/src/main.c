/** KView owns the foreground session, directory views and command effects. */
#include "kos.h"
#include "kos/keyboard.h"
#include "kos/timer.h"
#include "kos/gfx.h"
#include "scene.h"

enum { ABOUT=1, QUIT, OPEN, NEW, UP, RELOAD, PATH, CLOSE, FULL, BACK, CLEAR, LIST, ICONS, SELECT, FOCUS };
static const struct ui_item system_items[] = {
    {"About KView...",ABOUT,0}, {0,0,0}, {"Return to Shell",QUIT,0}
};
static const struct ui_item commands[] = {
    {"Open",OPEN,0}, {"Open in New Window",NEW,0}, {"Open Parent",UP,0},
    {"Refresh",RELOAD,0}, {"Show Path...",PATH,0}, {"Close",CLOSE,0},
    {"Full / Restore",FULL,0}, {"Send to Back",BACK,0}, {"Clear Selection",CLEAR,0},
    {"List",LIST,0}, {"Icons",ICONS,0}, {"Select",SELECT,0}
};
static struct ui_item available[12];
#define disabled(cmd) available[(cmd)-OPEN].disabled
static const struct ui_heading bar[] = {
    {0,system_items,4,36,106,3}, {"File",available,40,36,126,6},
    {"View",available+6,76,36,106,5}
};
static const struct ui_heading choose = {0,available+11,0,0,58,1};
static const struct ui_heading device = {0,available,0,0,126,2};
static struct ui_menu menu;
static uint8_t target, chosen, click;
enum { LAUNCH=300 };
/* One immutable request until EXEC returns, then the optional alert text. */
static char request[KOS_PATH_MAX];
#define can_open(v,n) ((n)!=NONE && (v)->entries[n].reserved)
static uint32_t when;
static int timer;
static const struct ui_rect button = {226, 124, 286, 136};

/**
 * The dialog borrows the save area after menu restoration.
 *
 * Implementation walkthrough:
 * 1. On dismissal restore and return. Otherwise save the covered pixels.
 * 2. Frame the panel and show its path or application information.
 * 3. Finish the shared Close button, keeping the first drawing error.
 */
static int about(uint8_t restore, char *path)
{
    static const struct gfx_text_style normal = {UI_BLACK, UI_WHITE, 0, GFX_FONT_6X8};
    static const struct gfx_text_style small = {UI_DARK, UI_WHITE, 0, GFX_FONT_4X6};
    static const struct ui_rect panel = {148, 73, 364, 150};
    static const struct ui_rect borders[] = {
        {148,73,364,150}, {150,74,362,149}, {154,76,358,147}, {156,77,356,146},
        {220,121,292,139}, {222,122,290,138}, {224,123,288,137}, {226,124,286,136}
    };
    int rc;
    uint8_t i;
    /* Phase 1. Only one panel may own the saved pixels. */
    if (restore) return gfx_copy_rect(148, 256, 148, 73, 216, 77);
    rc = gfx_copy_rect(148, 73, 148, 256, 216, 77);
    /* Phase 2. A full path occupies at most three 48-character lines. */
    for (i = 0; !rc && i < 8; ++i)
        rc = ui_fill(&borders[i], &panel, i & 1 ? UI_WHITE : UI_BLACK);
    if (path) {
        char line[49];
        for (i=85; !rc; i+=10) {
            unsigned int len=strlcpy(line,path,sizeof line);
            rc=gfx_text(160,i,line,&small);
            if (len<sizeof line) break;
            path+=48;
        }
    } else {
        if (!rc) rc = gfx_text(240, 85, "KView", &normal);
        if (!rc) rc = gfx_text(190, 98, "A desktop for KonaOS", &normal);
        if (!rc) rc = gfx_text(198, 110, "Zephyr-80    512 x 212 pixels", &small);
    }
    /* Phase 3. Both panels use the same button face. */
    if (!rc) rc = gfx_text(242, 126, "Close", &normal);
    return rc;
}

/** A list is one column. The two icon grids use powers of two. */
static uint8_t rowof(uint8_t step, uint8_t index)
{
    if (step==1) return index;
    return step==2 ? index>>1 : index>>3;
}

/** Clamp a row offset and synchronize the front track. */
static void position(uint8_t id, int row)
{
    struct view *v=&view[id];
    uint8_t full=desk.slot[id].full;
    uint8_t total=rowof(v->step,v->count+v->step-1);
    v->rows=v->icons ? (full ? 6 : 2) : (full ? 20 : 6);
    if (row+v->rows>total) row=(int)total-v->rows;
    if (row<0) row=0;
    /* Offset changes repaint the previous selected tail only if it was
     * visible. Negative byte differences wrap outside the row range. */
    prior_row=v->selected-v->first;
    v->first=row*v->step;
    if (id==desk.front)
        ui_scroll_set(&thumb,desk.slot[id].bounds.top+20,full ? 172 : 38,
                      v->rows,total,row);
}

/** Interpret the saved item index in the destination layout. */
static void align_view(uint8_t id)
{
    struct view *v=&view[id];
    v->step=v->icons ? (desk.slot[id].full ? 8 : 2) : 1;
    position(id,rowof(v->step,v->first));
}

/**
 * Implementation walkthrough:
 * 1. On refresh retain an exact identity before replacing the snapshot.
 * 2. Probe one extra row. Recheck a zero once, since a provider can consume
 *    a prior empty listing's end marker at the initial cookie.
 * 3. Discard refused or oversized results. Resolve the old identity by
 *    complete name and kind, then replace the slot's artwork.
 */
static int load(uint8_t id, uint8_t refresh)
{
    struct view *v=&view[id];
    struct kos_ns_entry old;
    unsigned int cookie=0;
    const char *message=0;
    uint8_t i,keep=refresh && v->selected!=NONE;
    int n;
    /* Phase 1. A new path invalidates both offsets and the old index. */
    if (keep) old=v->entries[v->selected];
    if (!refresh) v->saved_first=v->first=0;
    v->selected=NONE;
    /* Phase 2. A parked continuation remains owned by the provider. */
    n=list(v->path,&cookie,v->entries,ITEMS+1);
    if (!n) {
        cookie=0;
        n=list(v->path,&cookie,v->entries,ITEMS+1);
    }
    /* Phase 3. A failed batch may have written partial records. */
    if (n<0) message="Unavailable";
    else if (n>ITEMS) message="More than 32 entries";
    else if (!n) message="Empty";
    v->count=message ? 0 : n;
    if (keep) for (i=0;i<v->count;++i)
        if (old.flags==v->entries[i].flags && !strcmp(old.name,v->entries[i].name))
            v->selected=i;
    align_view(id);
    return scene_tiles(id,message);
}

/** Start a slot at its normal frame with an independent path copy. */
static void create(uint8_t id, const char *path)
{
    static const struct ui_rect initial[] = {{64,38,228,105},{176,74,340,141}};
    ui_window_open(&desk,id,initial+id);
    view[id].icons=id;
    strlcpy(view[id].path,path,KOS_PATH_MAX);
}

/** Derive enablement for the frozen target of a menu. */
static void options(uint8_t id, uint8_t n)
{
    struct view *v=&view[id];
    uint8_t no=!desk.slot[id].open;
    disabled(OPEN)=!can_open(v,n);
    disabled(NEW)=no || desk.slot[id^1].open || (n!=NONE && !folder(v,n));
    disabled(UP)=no || strrchr(v->path,'/')==v->path;
    disabled(RELOAD)=disabled(PATH)=disabled(CLOSE)=disabled(FULL)=no;
    disabled(BACK)=no || !desk.slot[id^1].open;
    disabled(CLEAR)=no || v->selected==NONE;
    disabled(LIST)=disabled(ICONS)=no;
}

/** Preserve the keyboard target until a context press overrides it. */
static void refresh(void)
{
    target=desk.front;
    chosen=desk.slot[target].open ? view[target].selected : NONE;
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
        while (x>=60) { x-=60; ++i; }
        if (i>=v->step) return NONE;
        while (y>=27) { y-=27; i+=v->step; }
        if (!y || y==17 || (y<17 ? x<14 || x>=46 : x<6 || x>=54)) return NONE;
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
        disabled(NEW)=desk.slot[0].open && desk.slot[1].open;
        return &device;
    }
    part=ui_part(&desk.slot[target],target==desk.front,e->x,e->y);
    if (part==UI_TITLE || part==UI_CLOSE || part==UI_FULL) return 0;
    chosen=part==UI_CONTENT ? hit(target,e) : NONE;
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

/**
 * Implementation walkthrough:
 * 1. Resolve a device or frozen item before switching the front slot.
 * 2. Reuse the current view or populate a free slot. Never concatenate
 *    before checking the complete path including separator and NUL.
 * 3. Recompute front geometry after depth changes and restore the arrow
 *    only after synchronous work. Drawing failures end the session.
 */
static int command(uint8_t cmd, uint8_t id)
{
    struct view *v;
    int rc;
    uint8_t n=chosen;
    /* Phase 1. Selection has a short path on the unobstructed front. */
    click=0;
    if (cmd==BACK && (id!=desk.front || disabled(BACK))) return 0;
    if (id==desk.front && (cmd==SELECT || cmd==CLEAR))
        return scene_select(cmd==CLEAR ? NONE : n);
    rc=scene_busy();
    if (rc) return rc;
    /* Phase 2. Never dereference a device as a directory slot. */
    if (id==UI_DESKTOP) {
        id=!desk.slot[0].open ? 0 : !desk.slot[1].open ? 1 : desk.front;
        create(id,volume[n]);
        rc=load(id,0);
    } else {
        v=&view[id];
        /* Freeze the complete executable identity before any focus or row
         * change. A refused join leaves the directory path intact. */
        if (cmd==OPEN && n!=NONE && v->entries[n].reserved==64) {
            const struct kos_ns_entry *file=v->entries+n;
            unsigned int len=strlcpy(request,v->path,sizeof request);
            if (len+1+file->name_length>sizeof request) request[0]=0;
            else {
                request[len++]='/';
                memcpy(request+len,file->name,file->name_length);
            }
            return LAUNCH;
        }
        ui_window_focus(&desk,id);
        if (cmd==BACK || cmd==CLOSE) ui_window_back(&desk,cmd==CLOSE);
        else if (cmd==FULL) {
            ui_window_full(&desk);
            if (desk.slot[id].full) {
                v->saved_first=v->first;
                v->first=0;
            } else v->first=v->saved_first;
        } else if (cmd==SELECT || cmd==FOCUS) { if (cmd==SELECT) v->selected=n; }
        else if (cmd==LIST || cmd==ICONS) {
            v->icons=cmd==ICONS;
            v->first=v->saved_first=v->selected==NONE ? 0 : v->selected;
        } else {
            const struct kos_ns_entry *entry=n==NONE ? 0 : v->entries+n;
            if (cmd==NEW) {
                id^=1;
                create(id,v->path);
                v=&view[id];
            }
            if (cmd==UP) *strrchr(v->path,'/')=0;
            if ((cmd==OPEN || cmd==NEW) && entry) {
                unsigned int len=strlen(v->path);
                if (len+1+entry->name_length>KOS_PATH_MAX) {
                    v->first=v->count=0;
                    v->selected=NONE;
                    rc=scene_tiles(id,"Path too long");
                    goto repaint;
                }
                v->path[len++]='/';
                memcpy(v->path+len,entry->name,entry->name_length);
            }
            rc=load(id,cmd==RELOAD);
        }
    }
    /* Phase 3. All geometry is live before publishing the new scene. */
repaint:
    id=desk.front;
    v=&view[id];
    if (desk.slot[id].open) align_view(id);
    if (!rc) rc=scene_draw();
    return rc ? rc : scene_pointer();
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
        static const char keys[]="\rnpr wf\t li";
        const char *k;
        if (key==' ') return 0;
        if (key>='A' && key<='Z') key+=32;
        k=strchr(keys,key);
        if (k && !available[k-keys].disabled) return command(OPEN+(k-keys),id);
        return 0;
    }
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
    if (rc==UI_FULL) return command(FULL,desk.front);
    if (rc==UI_MOVED) {
        position(desk.front,thumb.offset);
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
    if (!e->pressed) return part==UI_CONTENT ? scroll(id,e->wheel) : 0;
    /* Phase 2. A rear press only activates the slot. */
    if (e->pressed&MOUSE_RIGHT) return command(BACK,id);
    if (!(e->pressed&MOUSE_LEFT)) return 0;
    if (id!=desk.front) return command(FOCUS,id);
    if (part==UI_TITLE) return title(e);
    desk.clicked=0;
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

/**
 * Implementation walkthrough:
 * 1. Establish a blanked session and persistent window state.
 * 2. Follow the hotspot then give captured interactions exclusive input.
 * 3. Dispatch once after restoration. Never expose a partial event.
 */
static int desktop(int keys, int mouse, uint8_t resume)
{
    static struct mouse state;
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
        for (i=0; !rc && i<2; ++i) {
            if (!resume && volume[i^1]) create(i,volume[i^1]);
            if (desk.slot[i].open) rc=load(i,resume);
        }
    }
    refresh();
    if (!rc) rc=scene_draw();
    if (!rc) rc=ui_bar(&menu,bar,3);
    if (!rc && request[0]) { rc=about(0,request); modal=1; }
    if (!rc) rc=scene_pointer();
    if (!rc) rc=gfx_pointer_show(state.x,state.y);
    if (!rc) rc=gfx_wait();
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
        /* Phase 2. Idle unless a menu or title needs continuous tracking. */
        if (menu.open || desk.tracking || thumb.tracking) {
            rc=ui_poll(&state,&e);
            if (!rc) continue;
        } else rc=ui_wait(&state,&e);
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
        } else if (cmd) rc=command(cmd,menu.context ? target : desk.front);
        else if (e.key) rc=keyboard(e.key);
        else if (e.present && (e.pressed || e.wheel)) rc=pointer(&e);
        refresh();
    }
    return rc;
}

/**
 * Run one child at a time between independent VIDEO leases.
 *
 * Implementation walkthrough:
 * 1. Acquire before drawing. Only an explicit Open may leave a request.
 * 2. Recheck the frozen path and file kind with busy feedback visible.
 *    Finish rendering and hide before surrendering VIDEO on every exit.
 * 3. Execute once with no active reader or terminal invitation. A refused
 *    path uses the same reconstruction loop. Never retry a child.
 */
static int sessions(int keys,int mouse)
{
    uint8_t resume=0;
    for (;;) {
        struct kfs_stat file;
        uint16_t status;
        int rc,hide,valid=0;
        /* Phase 1. A failed acquire owns no drawable surface. */
        rc=gfx_open();
        if (rc) return rc;
        rc=desktop(keys,mouse,resume);
        /* Phase 2. Allow one full scan of the wait pointer before hide. */
        if (rc==LAUNCH) {
            valid=!stat(request,&file) && file.type==KFS_TYPE_FILE;
            rc=gfx_wait();
            if (!rc) rc=gfx_wait_vblank();
            if (!rc) rc=gfx_wait_vblank();
            if (!rc) rc=LAUNCH;
        }
        hide=gfx_pointer_hide();
        gfx_close();
        if (rc!=LAUNCH) return rc;
        if (hide) return hide;
        /* Phase 3. The path buffer becomes dialog storage only on return. */
        if (!valid || kos_exec_status(request,0,&status))
            memcpy(request,"Launch refused",15);
        else if (status) {
            uint8_t i=9;
            memcpy(request,"Exit ",5);
            request[i]=0;
            do {
                request[--i]="0123456789ABCDEF"[status&15];
                status>>=4;
            } while (i>5);
        } else request[0]=0;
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
    timer = timer_open();
    rc = timer < 0 ? timer : sessions(keyboard,mouse);
    /* Phase 3. The shell reacquires its own display and input. */
    if (timer >= 0) (void)unbind((unsigned char)timer);
    (void)unbind((unsigned char)mouse);
    (void)keyboard_close(keyboard);
    return rc;
}
