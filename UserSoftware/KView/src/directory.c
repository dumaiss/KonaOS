/** Cold directory operations borrow the resident view table. */
#include "launch.h"

/** Interpret the saved item index in the destination layout. */
void align_view(uint8_t id)
{
    struct view *v=&view[id];
    v->step=v->icons ? (desk.slot[id].full ? 8 : 4) : 1;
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
int load(uint8_t id, uint8_t refresh)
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
    else if (n>ITEMS) message="More than 64 entries";
    else if (!n) message="Empty";
    v->count=message ? 0 : n;
    if (keep) for (i=0;i<v->count;++i)
        if (old.flags==v->entries[i].flags && !strcmp(old.name,v->entries[i].name))
            v->selected=i;
    align_view(id);
    return scene_tiles(id,message);
}

/** Start a slot at its normal frame with an independent path copy. */
void create(uint8_t id, const char *path)
{
    static const struct ui_rect initial[UI_WINDOWS] = {
        {2, 13, 222, 111},
        {226, 13, 446, 111},
        {2, 113, 222, 211},
        {226, 113, 446, 211}
    };
    ui_window_open(&desk,id,initial+id);
    view[id].icons=path[1]=='f';
    strlcpy(view[id].path,path,KOS_PATH_MAX);
}

void item_path(uint8_t id, uint8_t n, char *out)
{
    const struct view *v=view+id;
    const struct kos_ns_entry *e=v->entries+n;
    unsigned int len=strlcpy(out,v->path,KOS_PATH_MAX);
    if (len+1+e->name_length>KOS_PATH_MAX) *out=0;
    else {
        out[len++]='/';
        memcpy(out+len,e->name,e->name_length);
    }
}

