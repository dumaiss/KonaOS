/** Own the single file modal and its borrowed launch, preview and save storage. */
#include "kos/gfx.h"
#include "kos/timer.h"
#include "files.h"

struct file_modal file_modal;

/** Complete a visible scan before entering a synchronous provider call. */
int file_post(void)
{
    int rc=gfx_wait();
    if (!rc) rc=gfx_wait_vblank();
    if (!rc) rc=gfx_wait_vblank();
    return rc;
}

/** Show a result in the existing modal save. */
int file_outcome(const char *title, const char *path, const char *message)
{
    int rc;
    file_modal.form=OUTCOME;
    rc=file_panel(title,path,message,"Close");
    return rc ? rc : FILES;
}

/** Recheck kind using the frozen absolute path. */
int file_current(struct kfs_stat *st)
{
    int rc=stat(job.request,st);
    if (!rc && st->type!=(file_modal.directory ? KFS_TYPE_DIR : KFS_TYPE_FILE))
        rc=file_modal.directory ? -KOS_ENOTDIR : -KOS_EISDIR;
    return rc;
}

/** Check whether the window shows the direct parent of this target. */
static uint8_t parent_of(const char *parent, const char *item)
{
    uint8_t n=strrchr(item,'/')-item;
    return strlen(parent)==n && !memcmp(parent,item,n);
}

/** Refresh open parent views and rebase paths under a successful directory
 * rename. A deleted or overlong descendant goes back to the original parent. */
static int repaint(const char *touched, uint8_t applied)
{
    uint8_t id;
    int rc=file_save(1);
    uint8_t n=strlen(job.request);
    uint8_t nested=file_modal.directory && (file_modal.operation==RENAME || file_modal.operation==DELETE);
    for (id=0; !rc && id<UI_WINDOWS; ++id) {
        struct view *v=&view[id];
        uint8_t keep=1;
        if (!desk.slot[id].open) continue;
        if (nested &&
            !memcmp(v->path,job.request,n) && (!v->path[n] || v->path[n]=='/')) {
            if (applied) {
                uint8_t dest=strlen(job.cwd), tail=strlen(v->path+n)+1;
                if (file_modal.operation==RENAME && dest+tail<=KOS_PATH_MAX) {
                    /* Preview and copy are idle during this short borrow. */
                    memcpy(file_bytes,v->path+n,tail);
                    memcpy(v->path,job.cwd,dest);
                    memcpy(v->path+dest,file_bytes,tail);
                } else {
                    uint8_t parent=strrchr(job.request,'/')-job.request;
                    memcpy(v->path,job.request,parent);
                    v->path[parent]=0;
                    keep=0;
                }
            }
        } else if (!parent_of(v->path,touched)) continue;
        rc=load(id,keep);
    }
    if (!rc) rc=scene_draw();
    return rc;
}

/** Keep the target in its frozen parent. The provider checks 8.3 syntax. */
static int append_name(void)
{
    char *out=job.cwd+strlen(job.cwd);
    const char *name=job.args;
    char c;
    if (!*name || *name=='.' || strchr(name,'/') || strchr(name,'\\') ||
        out-job.cwd+1+strlen(name)>=KOS_PATH_MAX) return 0;
    *out++='/';
    while ((c=*name++)) *out++=c>='a' && c<='z' ? c-32 : c;
    *out=0;
    return 1;
}

/** Undo the local leaf join after refusal. The saved scene and frozen source
 * remain live. A new affirmation will validate that source again. */
int file_edit_again(const char *message)
{
    *strrchr(job.cwd,'/')=0;
    return file_name_form(message);
}

/** Restore the scene, refresh affected views and show any named outcome. */
int file_finish(const char *path, int status, uint8_t applied, const char *title)
{
    int rc=repaint(path,applied);
    if (rc) return rc;
    if (!title) { job.request[0]=0; return 0; }
    rc=file_save(0);
    return rc ? rc : file_outcome(title,path,status ? file_reason(status) : "Readback verified");
}

/** Execute an affirmative operation or start the paced raw copy. */
int file_apply(void)
{
    struct kfs_stat st;
    int rc, status=0;
    uint8_t del=file_modal.operation==DELETE;
    const char *path=del ? job.request : job.cwd;
    if (!del && !append_name()) {
        rc=file_field("Use a valid 8.3 name");
        return rc ? rc : FILES;
    }
    if ((file_modal.operation==RENAME || file_modal.operation==COPY) && !strcmp(job.request,job.cwd))
        return file_edit_again("Same item");
    rc=file_panel(file_modal.operation==COPY ? "Copying" : "Working",path,0,"Cancel");
    if (!rc) rc=file_post();
    if (rc) return rc;
    if (file_modal.operation==COPY) {
        copy_begin();
        file_modal.form=COPYING;
        return FILES;
    }
    if (file_modal.operation!=MKDIR) {
        status=file_current(&st);
        if (!status && !del) status=file_current(&st);
    }
    if (status) return file_finish(path,status,0,"Refused");
    if (del) status=file_modal.directory ? rmdir(job.request) : unlink(job.request);
    else if (file_modal.operation==RENAME) status=rename(job.request,job.cwd);
    else status=mkdir(job.cwd);
    if (!del && (status==-KOS_EEXIST || status==-KOS_EINVAL || status==-KOS_EROFS))
        return file_edit_again(file_reason(status));
    return file_finish(path,status,!status,status ? "Refused" : 0);
}

