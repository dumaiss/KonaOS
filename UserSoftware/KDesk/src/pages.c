/** Private pages. The kernel allows 16 prepared views for each process, so
 * only the two windows used last keep theirs. */
#include "desk.h"
#include "zones.h"

struct kv_widget *records;
static struct { struct kview view; uint8_t owner; } pool[2]; /* window plus one */
static uint8_t last;

static void drop(uint8_t k)
{
    if (pool[k].owner) (void)vfree(&pool[k].view);
    pool[k].owner=0;
}

int page_map(uint8_t i)
{
    int rc;
    if (pool[last].owner!=i+1) {
        last^=1;
        if (pool[last].owner!=i+1) {
            drop(last);
            rc=xview(window[i].page,0,KV_PAGE_BYTES,ZONE_PAGE,&pool[last].view);
            if (rc) return rc;
            pool[last].owner=i+1;
        }
    }
    rc=vopen(&pool[last].view);
    if (!rc) {
        records=pool[last].view.ptr;
        widget_root(i,0);
    }
    return rc;
}

void page_unmap(void)
{
    (void)vclose(&pool[last].view);
}

int page_new(uint8_t i)
{
    int rc;
    if (window[i].page>=0) return 0;
    rc=xalloc(KV_PAGE_BYTES,0);
    if (rc<0) return rc;
    window[i].page=rc;
    return 0;
}

void page_free(uint8_t i)
{
    uint8_t k;
    for (k=0; k<2; ++k)
        if (pool[k].owner==i+1) drop(k);
    if (window[i].page>=0) (void)xfree(window[i].page);
    window[i].page=-1;
    window[i].records=window[i].menus=0;
    window[i].focus=NONE;
}
