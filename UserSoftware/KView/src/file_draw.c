/** The foreground modal borrows saved pixels and consumes text synchronously. */
#include "kos/gfx.h"
#include "files.h"

static const struct ui_rect panel={96,69,416,146};
const struct ui_rect file_button={226,124,286,136};
static const struct ui_rect rim={224,123,288,137};
static const struct ui_rect gauge={112,109,368,116};
static const struct gfx_text_style ink={UI_BLACK,UI_WHITE,0,GFX_FONT_6X8};
static const struct gfx_text_style small={UI_BLACK,UI_WHITE,0,GFX_FONT_4X6};
/** Copy the complete modal, using the same save band as the closed menu. */
int file_save(uint8_t restore)
{
    return gfx_copy_rect(96,restore ? 256 : 69,96,restore ? 69 : 256,320,77);
}

/** Two 64-character lines cover the largest absolute path. */
static int path_text(const char *path)
{
    char line[65];
    unsigned int n=strlcpy(line,path,sizeof line);
    int rc=gfx_text(112,88,line,&small);
    if (!rc && n>=sizeof line) rc=gfx_text(112,96,path+64,&small);
    return rc;
}

/** Replace the face without changing ownership of the saved scene. */
int file_panel(const char *title, const char *path, const char *message, const char *action)
{
    int rc=ui_fill(&panel,&panel,UI_BLACK);
    if (!rc) rc=gfx_fill_rect(98,70,316,75,UI_WHITE,GFX_OP_COPY);
    if (!rc) rc=gfx_text(112,76,title,&ink);
    if (!rc && path) rc=path_text(path);
    if (!rc && message) rc=gfx_text(112,111,message,&ink);
    if (!rc) rc=ui_fill(&rim,&panel,UI_BLACK);
    if (!rc) rc=ui_fill(&file_button,&file_button,UI_WHITE);
    if (!rc) rc=gfx_text(230,126,action,&ink);
    return rc;
}

/** Draw the current draft, keeping it intact on overflow. */
int file_field(const char *message)
{
    int rc=gfx_fill_rect(112,106,288,13,UI_WHITE,GFX_OP_COPY);
    if (!rc) rc=gfx_text(112,109,job.args,&ink);
    if (!rc && message) rc=gfx_text(196,109,message,&ink);
    return rc;
}

/** Quantize the known extent into the even pixels of the reusable gauge. */
static int progress_width(void)
{
    unsigned long unit=(copy.length+127)/128;
    unsigned long done=copy.length-copy.left;
    int width=0;
    if (!unit) return 0;
    if (!copy.left) return 256;
    while (done>=unit) {
        done-=unit;
        width+=2;
    }
    return width;
}

/** Redraw the visible portion from the application-owned byte counters. */
int file_progress(void)
{
    return ui_progress(&gauge,progress_width());
}

/** Preserve provider-specific outcomes that help the user act. */
const char *file_reason(int rc)
{
    switch (rc) {
    case COPY_CANCELLED: return "Cancelled";
    case COPY_SHORT: return "Short transfer";
    case COPY_MISMATCH: return "Readback mismatch";
    case -KOS_EEXIST: return "Name exists";
    case -KOS_ENOTEMPTY: return "Folder not empty";
    case -KOS_EROFS: return "Read-only";
    case -KOS_ENOSPC: return "Out of space";
    case -KOS_EMFILE: return "No file handles";
    case -KOS_ENODEV: case -KOS_ESTALE: return "No media";
    case -KOS_ENOENT: return "Item missing";
    case -KOS_EISDIR: case -KOS_ENOTDIR: return "Item kind changed";
    case -KOS_EINVAL: return "Invalid path";
    }
    return "File error";
}


/** About, Show Path and launch alerts borrow the shared modal save. */
int about(uint8_t restore, char *path)
{
    int rc=file_save(restore);
    if (restore || rc) return rc;
    if (path) return file_panel("KView",path,0,"Close");
    return file_panel("KView","A desktop for KonaOS","Zephyr-80    512 x 212 pixels","Close");
}

