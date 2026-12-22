/** Capture a file command while the menu's complete item identity is live. */
#include "files.h"

/** Display the known size, type and write protection. */
static int file_information(const struct kfs_stat *st)
{
    char message[21];
    unsigned long bytes=st->size;
    uint8_t i=13;
    uint8_t readonly=(st->attributes & KFS_ATTR_READONLY) || job.request[1]=='s';
    if (file_modal.directory) return file_outcome("Folder",job.request,readonly ? "Read-only" : 0);
    memcpy(message,"Size 00000000h bytes",sizeof message);
    do { message[--i]="0123456789ABCDEF"[bytes&15]; bytes>>=4; } while (i>5);
    return file_outcome(readonly ? "Read-only file" : "File",job.request,message);
}

/** Freeze both targets while the menu's selected row still names the item. */
int file_begin(uint8_t cmd, uint8_t id)
{
    struct kfs_stat st;
    const struct view *source, *destination;
    int rc;
    if (id>=UI_WINDOWS || !desk.slot[id].open) return 0;
    source=view+id;
    destination=source;
    file_modal.operation=cmd;
    job.args[0]=0;
    file_modal.draft_full=0;
    file_modal.directory=folder(source,chosen);
    if (cmd==MKDIR) strlcpy(job.request,source->path,sizeof job.request);
    else {
        if (chosen==NONE) return 0;
        item_path(id,chosen,job.request);
    }
    rc=file_save(0);
    if (rc) return rc;
    if (!job.request[0]) return file_outcome("Refused",0,"Path too long");
    if (cmd==COPY) {
        uint8_t dst=other_writable(id);
        if (dst!=NONE) destination=view+dst;
    }
    strlcpy(job.cwd,destination->path,sizeof job.cwd);
    if (cmd!=INFO && job.cwd[1]!='f') return file_outcome("Refused",job.cwd,"Read-only");
    if (cmd==COPY && file_modal.directory) return file_outcome("Refused",job.request,"Choose a file");
    if (cmd==COPY || cmd==RENAME) {
        const char *name=source->entries[chosen].name;
        if (strlen(name)<=12) strlcpy(job.args,name,13);
    }
    if (cmd==DELETE || cmd==INFO) {
        rc=file_panel("Checking item",job.request,0,"Cancel");
        if (!rc) rc=file_post();
        if (rc) return rc;
        rc=file_current(&st); /* Consume any matching one-shot listing metadata. */
        if (!rc && cmd==INFO) rc=file_current(&st);
        if (rc) return file_outcome("Refused",job.request,file_reason(rc));
        if (cmd==INFO) return file_information(&st);
        file_modal.form=DELETE_FORM;
        rc=file_panel(file_modal.directory ? "Delete empty folder?" : "Delete file?",job.request,
                      "Y  Delete     Esc  Cancel","Delete");
    } else return file_name_form(0);
    return rc ? rc : FILES;
}

/** Redraw the current draft in the already saved modal rectangle. */
int file_name_form(const char *message)
{
    uint8_t cmd=file_modal.operation;
    const char *title=cmd==COPY ? "Copy to folder" : (cmd==RENAME ? "Rename in folder" : "New folder in");
    int rc;
    file_modal.form=NAME_FORM;
    rc=file_panel(title,job.cwd,0,cmd==COPY ? "Copy" : "OK");
    if (!rc) rc=file_field(message);
    return rc ? rc : FILES;
}

