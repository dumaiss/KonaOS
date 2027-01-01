/** Borrow a visible APP preview between foreground input samples. */
#include "kos/app.h"
#include "kos/gfx.h"
#include "scene.h"

#define PREVIEW_X 336
#define PREVIEW_Y 212

/** Preview consumes the entry path before filling the same buffer.
 * A file modal borrows this permanent storage only while preview is idle. */
uint8_t file_bytes[APP_INFO_SIZE];

uint8_t preview_lost;

/**
 * Read precisely the local APPINFO record, with no catalog or retained
 * descriptor. Preserve the first error while attempting every owed close.
 */
static int read_info(uint8_t id, uint8_t n)
{
    int handle, rc, closed;
    long offset;

    item_path(id,n,(char *)file_bytes);
    if (!file_bytes[0]) return -KOS_EINVAL;
    handle=open((char *)file_bytes,KFS_O_READ);
    if (handle<0) return handle;
    offset=seek(handle,APP_INFO_RECORD*512L,KFS_SEEK_SET);
    if (offset==APP_INFO_RECORD*512L) {
        rc=read(handle,file_bytes,APP_INFO_SIZE);
        if (rc>=0) rc=rc==APP_INFO_SIZE ? 0 : -KOS_EIO;
    } else rc=offset<0 ? (int)offset : -KOS_EIO;
    closed=close(handle);
    return rc ? rc : closed;
}

/** Locate an even-aligned marker in this layout's row. */
static void marker(struct ui_rect *out, uint8_t id, uint8_t n)
{
    const struct ui_rect *b=&desk.slot[id].bounds;
    const struct view *v=view+id;
    int x,y;
    if (v->icons) {
        icon_cell(id,n,&x,&y);
        out->left=x+8;
        out->top=y+1;
        out->right=x+40;
        out->bottom=y+17;
    } else {
        out->left=b->left+6;
        out->top=b->top+13+9*(n-v->first);
        out->right=out->left+10;
        out->bottom=out->top+6;
    }
}

/**
 * Implementation walkthrough:
 * 1. Validate the two bounded planes independently and draw only this view's.
 * 2. Upload through one transient tile in the existing artwork band.
 *    Complete the stream before any copy, including after a short write.
 * 3. Copy only exposed fragments and apply the current list selection's XOR.
 */
static int draw(const struct ui_rect *box, const struct ui_rect *parts,
                uint8_t count, uint8_t icons, uint8_t selected)
{
    /* Phase 1. No graphics state is borrowed until validation completes. */
    const uint8_t *pixels=file_bytes+(icons ? APP_ICON_DESKTOP : APP_ICON_SMALL);
    uint16_t bytes=icons ? APP_ICON_DESKTOP_BYTES : APP_ICON_SMALL_BYTES;
    int rc,wrote;
    if (app_preview_check(file_bytes) || !app_icon_check(pixels,bytes)) return 0;
    /* Phase 2. Both the direct upload and source offsets are even in G6. */
    rc=gfx_upload_begin(PREVIEW_X,PREVIEW_Y,box->right-box->left,box->bottom-box->top);
    if (rc) return rc;
    wrote=gfx_upload_write(pixels,bytes);
    rc=gfx_upload_end();
    if (wrote!=bytes) return -KOS_EIO;
    /* Phase 3. The rear never paints through the current front frame. */
    while (!rc && count--) {
        rc=ui_tile(box,parts,PREVIEW_X,PREVIEW_Y);
        if (!rc && selected) rc=gfx_fill_rect(parts->left,parts->top,
                         parts->right-parts->left,parts->bottom-parts->top,
                         UI_WHITE,GFX_OP_XOR);
        ++parts;
    }
    return rc;
}

/** Discard stale work for all views on the affected volume. The next
 * input turn handles a single re-enumeration and generic repaint. */
static void invalidate(uint8_t id)
{
    char volume_id=view[id].path[1];
    for (id=0; id<FOLDERS; ++id)
        if (desk.slot[id].open && view[id].path[1]==volume_id) {
            preview_next[id]=NONE;
            preview_lost|=1<<id;
        }
}

/** Clip visible box against all open windows above order index `pos`. */
static uint8_t clip_above(struct ui_rect *out, uint8_t pos, const struct ui_rect *box)
{
    struct ui_rect cur[8], next[8], frags[4];
    uint8_t count=1, k, i, f, n;
    cur[0]=*box;
    for (k=pos+1; k<desk.count && count; ++k) {
        const struct ui_rect *cover=&desk.slot[desk.order[k]].bounds;
        n=0;
        for (i=0; i<count; ++i) {
            f=ui_exposed(frags,&cur[i],cover);
            while (f && n<8) next[n++]=frags[--f];
        }
        count=n;
        for (i=0; i<count; ++i) cur[i]=next[i];
    }
    for (i=0; i<count; ++i) out[i]=cur[i];
    return count;
}

/**
 * Implementation walkthrough:
 * 1. Bound traversal by both the current viewport and snapshot length.
 * 2. Skip cells that cannot produce any visible preview.
 * 3. Consume at most one attempt. No queued path or clip survives a poll.
 */
int preview_step(void)
{
    uint8_t pos=desk.count;
    while (pos--) {
        uint8_t id=desk.order[pos];
        const struct view *v=view+id;
        uint8_t n,end;
        if (!IS_FOLDER(id)) continue;
        end=v->first+capacity(v);
        if (end>v->count) end=v->count;
        /* Phase 1. A closed or exhausted slot has the NONE sentinel. */
        while ((n=preview_next[id])<end) {
            struct ui_rect box, visible, parts[8];
            struct ui_rect client=desk.slot[id].bounds;
            uint8_t count;
            int rc;
            ++preview_next[id];
            if (v->entries[n].reserved!=APP_TILE) continue;
            /* Phase 2. An entirely occluded icon never opens its file. */
            marker(&box,id,n);
            client.left+=2;
            client.right-=18;
            client.top+=12;
            --client.bottom;
            if (!ui_intersect(&visible,&box,&client)) continue;
            count=clip_above(parts,pos,&visible);
            if (!count) continue;
            /* Phase 3. Failure consumes this row as definitely as success. */
            rc=read_info(id,n);
            if (rc==-KOS_ESTALE || rc==-KOS_ENODEV) invalidate(id);
            return rc ? 0 : draw(&box,parts,count,v->icons,!v->icons && n==v->selected);
        }
        preview_next[id]=NONE;
    }
    return 0;
}
