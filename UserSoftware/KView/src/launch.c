/** Commands and dialogs share one CODE window with the scene and glyphs.
 * The saved pixels are owned by exactly one active panel. */
#include "kos/gfx.h"
#include "kos/app.h"
#include "files.h"
#include "clients.h"

/**
 * Implementation walkthrough:
 * 1. Resolve a device or frozen item before switching the front slot.
 * 2. Reuse the current view or populate a free slot. Never concatenate
 *    before checking the complete path including separator and NUL.
 * 3. Recompute front geometry after depth changes and restore the arrow
 *    only after synchronous work. Drawing failures end the session.
 */
int command(uint8_t cmd, uint8_t id)
{
    struct view *v;
    int rc;
    uint8_t n=chosen;
    /* Phase 1. Selection has a short path on the unobstructed front. */
    click=0;
    if (cmd==BACK && (id!=desk.front || disabled(BACK))) return 0;
    if (id==desk.front && (cmd==SELECT || cmd==CLEAR))
        return scene_select(cmd==CLEAR ? NONE : n);
    /* A program decides about its window, so nothing is drawn here. */
    if (id<UI_WINDOWS && !IS_FOLDER(id) && cmd==CLOSE) return client_ask(id);
    rc=scene_busy();
    if (rc) return rc;
    /* Phase 2. Never dereference a device as a directory slot. */
    if (id==UI_DESKTOP) {
        id=free_slot();
        /* All folder slots are open. Reuse the one nearest the front. */
        if (id==NONE) {
            uint8_t i=desk.count;
            do id=desk.order[--i]; while (!IS_FOLDER(id));
        }
        create(id,volume[n]);
        rc=load(id,0);
    } else {
        v=&view[id];
        /* Freeze the complete executable identity before any focus or row
         * change. A refused join leaves the directory path intact. */
        if ((cmd==OPEN || cmd==ARGS) && n!=NONE && program(v->entries[n].reserved)) {
            item_path(id,n,job.request);
            job.kind=v->entries[n].reserved;
            job.slot=id;
            job.index=n;
            job.flags=0;
            job.args[0]=0;
            if (cmd==ARGS && job.request[0]) return edit(0);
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
                id=free_slot();
                if (id==NONE) goto repaint;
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
    work|=WORK_EVENTS;
    if (IS_FOLDER(id) && desk.slot[id].open) align_view(id);
    if (!rc) rc=scene_draw();
    return rc ? rc : scene_pointer();
}

/** The editor shows the final 62 characters and an insertion bar. Count
 * and overflow feedback stay visible while the user corrects the draft. */
static int field(uint8_t full)
{
    static const struct gfx_text_style ink={UI_BLACK,UI_WHITE,0,GFX_FONT_6X8};
    char count[4];
    uint8_t n=strlen(job.args), first=n>62 ? n-62 : 0;
    int rc=gfx_fill_rect(64,92,384,10,UI_WHITE,GFX_OP_COPY);
    if (!rc) rc=gfx_text(68,93,job.args+first,&ink);
    if (!rc) rc=gfx_fill_rect(68+6*(n-first),93,2,8,UI_BLACK,GFX_OP_COPY);
    if (!rc) rc=gfx_fill_rect(64,108,384,10,UI_WHITE,GFX_OP_COPY);
    if (!rc && full) return gfx_text(68,109,"Too long. Backspace to edit, or Esc to cancel.",&ink);
    count[0]=count[1]='0';
    if (n>=100) { ++count[0]; n-=100; }
    while (n>=10) { ++count[1]; n-=10; }
    count[2]='0'+n;
    count[3]=0;
    if (!rc) rc=gfx_text(68,109,count,&ink);
    if (!rc) rc=gfx_text(86,109,"/123",&ink);
    if (!rc) rc=gfx_text(132,109,job.flags ?
        "F2  Pause on   Return with Space then period" : "F2  Pause off",&ink);
    return rc;
}

/**
 * Run one modal edit step with the command's frozen directory target.
 *
 * Implementation walkthrough:
 * 1. Save the panel only on entry. The menu has already restored its pixels.
 * 2. Consume every key here. A refused byte blocks accepting a cut-off tail.
 * 3. Restore on cancel, or show busy before relinquishing the entire display.
 */
int edit(int key)
{
    static const struct gfx_text_style ink={UI_BLACK,UI_WHITE,0,GFX_FONT_6X8};
    static uint8_t full;
    int rc=0;
    /* Phase 1. No mutable dialog storage belongs to the paint aperture. */
    if (!key) {
        full=0;
        rc=gfx_copy_rect(52,71,52,256,408,70);
        if (!rc) rc=gfx_fill_rect(52,71,408,70,UI_BLACK,GFX_OP_COPY);
        if (!rc) rc=gfx_fill_rect(54,72,404,68,UI_WHITE,GFX_OP_COPY);
        if (!rc) rc=gfx_text(68,78,"Open with Arguments",&ink);
        if (!rc) rc=gfx_text(212,78,view[job.slot].entries[job.index].name,&ink);
        if (!rc) rc=gfx_fill_rect(62,91,388,12,UI_BLACK,GFX_OP_COPY);
        if (!rc) rc=gfx_text(68,125,"Enter  Open       Esc  Cancel       Backspace  Erase",&ink);
        if (!rc) rc=scene_pointer();
    } else if (key==KEY_F2) job.flags^=KOS_EXEC_PAUSE;
    else {
        /* Phase 2. Keep the suffix unmodified on overflow. */
        int action=ui_edit_key(job.args,KOS_STARTUP_TAIL_MAX,key);
        if (action==-KOS_ENOSPC) full=1;
        else if (action==UI_EDIT_CHANGED) full=0;
        else if (action==UI_EDIT_CANCEL) {
            job.request[0]=0;
            return gfx_copy_rect(52,256,52,71,408,70);
        } else if (action==UI_EDIT_ACCEPT && !full) {
            /* Phase 3. The next ordinary Open always starts with a fresh draft. */
            rc=scene_busy();
            return rc ? rc : LAUNCH;
        } else return action<0 ? action : EDIT;
    }
    if (!rc) rc=field(full);
    return rc ? rc : EDIT;
}

/** Retain the failing operation separately from its provider error. */
static const char *failure;

/**
 * Establish child context. Only success creates a restore obligation.
 *
 * Implementation walkthrough:
 * 1. Revalidate the already absolute path, independently of process CWD.
 * 2. Preserve the exact current CWD in a separate permanent buffer.
 * 3. Switch to the containing window path as the last fallible operation.
 */
int prepare(void)
{
    struct kfs_stat file;
    int rc;
    /* Phase 1. The target snapshot cannot change while the dialog is active. */
    failure="Path too long";
    if (!job.request[0]) return -KOS_EINVAL;
    failure=0;
    rc=stat(job.request,&file);
    if (rc<0) return rc;
    if (file.type!=KFS_TYPE_FILE) return -KOS_EISDIR;
    /* Phase 2. Window paths do not represent the process CWD. */
    failure="Cannot save folder";
    rc=getcwd(job.cwd,sizeof job.cwd);
    if (rc<0) return rc;
    /* Phase 3. The permanent caller takes over before entering EXEC. */
    failure="Cannot enter folder";
    rc=chdir(view[job.slot].path);
    if (!rc) failure=0;
    return rc;
}

/** Preserve the launch outcome when context restoration also fails.
 * The complete name and both diagnostics fit in the former path buffer. */
void result(int rc, uint16_t status, int restore)
{
    const char *why=failure;
    char *p=job.request;
    *p=0;
    if (!rc && !status && !restore) return;
    p+=strlcpy(p,view[job.slot].entries[job.index].name,sizeof job.request);
    *p++=' ';
    if (!rc) {
        uint8_t i=4;
        memcpy(p,"Exit ",5);
        p+=5;
        do {
            p[--i]="0123456789ABCDEF"[status&15];
            status>>=4;
        } while (i);
        p+=4;
        *p=0;
    } else {
        if (!why) switch (rc) {
        case -KOS_ENOENT: why="Not found"; break;
        case -KOS_EBOARD: why="Wrong board"; break;
        case -KOS_ENOSPC: case -KOS_EMFILE: why="Out of resources"; break;
        case -KOS_EBUSY: why="Busy"; break;
        case -KOS_ESTALE: case -KOS_ENODEV: why="Media unavailable"; break;
        case -KOS_EISDIR: why="Not a file"; break;
        case -KRES_E_BAD: why="Invalid APP"; break;
        case -KOS_ENOTDIR: why="Folder unavailable"; break;
        case -KOS_EINVAL: why="Invalid EXE"; break;
        default: why="Read error"; break;
        }
        p+=strlcpy(p,"Refused - ",11);
        p+=strlcpy(p,why,24);
    }
    if (restore) strlcpy(p," / CWD restore failed",24);
}
