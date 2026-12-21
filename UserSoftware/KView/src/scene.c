/** KView desktop artwork and layout, in native pixels. */
#include "kos.h"
#include "kos/gfx.h"
#include "kos/ui.h"
#include "scene.h"

/** Fixed arrow. G6 crops the footprint beyond its top-left hot pair. */
static const uint8_t arrow[64] = {
        0x80, 0xc0, 0xa0, 0x90, 0x88, 0x84, 0x82, 0x81, 0x80, 0x80, 0x87, 0x92, 0xa9, 0xc9, 0x84, 0x07,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x40, 0xc0, 0x00, 0x00, 0x00, 0x80, 0x80,
        0x00, 0x00, 0x40, 0x60, 0x70, 0x78, 0x7c, 0x7e, 0x7f, 0x7f, 0x78, 0x6c, 0x46, 0x06, 0x03, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/** Packed card bitmap. Four two-bit pixel pairs per byte, low pair first. */
static const uint8_t card[] = {
    0x2a,0x00,0x00,0xa0,0xca,0xff,0xff,0xa3,0x32,0xcc,0x0c,0xa3,0x3c,0xcc,0x0c,0xa3,
    0xfc,0xff,0xff,0xa3,0x0c,0x00,0x00,0xa3,0xcc,0xff,0x3f,0xa3,0xcc,0x03,0x3c,0xa3,
    0xcc,0xff,0x3f,0xa3,0xcc,0x03,0x30,0xa3,0xcc,0xff,0x3f,0xa3,0xcc,0x03,0x3f,0xa3,
    0xcc,0xff,0x3f,0xa3,0x0c,0x00,0x00,0xa3,0xfc,0xff,0xff,0xa3,0x00,0x00,0x00,0xa0,
};

/** Packed rom bitmap. Four two-bit pixel pairs per byte, low pair first. */
static const uint8_t rom[] = {
    0x02,0x00,0x00,0x80,0x52,0x55,0x55,0x85,0x12,0x00,0x00,0x84,0x12,0xff,0xff,0x84,
    0x12,0xc3,0xcc,0x84,0x12,0xff,0xff,0x84,0x12,0x03,0xcc,0x84,0x12,0xff,0xff,0x84,
    0x12,0x00,0x00,0x84,0x52,0x55,0x55,0x85,0xf0,0xff,0xff,0x0f,0x0c,0x00,0x00,0x30,
    0x50,0x55,0x55,0x05,0x32,0x33,0x33,0xa3,0x32,0x33,0x33,0xa3,0x02,0x00,0x00,0x80,
};

int scene_pointer(void)
{
    return gfx_pointer_shape2(arrow, UI_OUTLINE, arrow + 32, UI_WHITE);
}

/** Upload one packed bitmap. Always end a started stream before returning. */
static int bitmap(int x, const uint8_t *pixels)
{
    static uint8_t pairs[256];
    static const uint8_t ink[]={0,17,34,51};
    uint8_t i=0,b=0;
    int rc,n;
    do {
        if (!(i&3)) b=*pixels++;
        pairs[i++]=ink[b&3];
        b>>=2;
    } while (i);
    rc=gfx_upload_begin(x,212,32,16);
    if (rc < 0) return rc;
    n = gfx_upload_write(pairs, sizeof pairs);
    rc = gfx_upload_end();
    return n == sizeof pairs ? rc : -KOS_EIO;
}

/** Hourglass replaces the pair without changing its hot coordinates. */
int scene_busy(void)
{
    static const uint8_t glass[64] = {
        255,129,129,129,66,36,24,24,24,24,36,66,129,129,129,255,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,126,126,0,0,0,0,0,0,0,24,60,126,102,0,0
    };
    return gfx_pointer_shape2(glass,UI_OUTLINE,glass+32,UI_WHITE);
}

/** Only KView owns names and metadata. Each slot has two columns of
 * sixteen 128×9 labels, starting at y=336. The title and device art
 * occupy the non-visible tail of page zero. */
struct ui_windows desk;
struct view view[2];
struct ui_scroll thumb;
uint8_t prior_row;
const char *volume[2];
static uint8_t mounted;
static const struct ui_rect desktop = {0,11,512,212};
static const struct gfx_text_style small = {UI_BLACK,UI_WHITE,0,GFX_FONT_4X6};
#define SX(id,n) ((id)*256+(((n)&16)*8))
#define SY(n) (336+((n)&15)*9)

/** Reserve the record's otherwise unused byte for a private type tile.
 * Directories take precedence over a file extension. */
static uint8_t kind(const struct kos_ns_entry *e)
{
    const char *s;
    if (e->flags & KOS_NS_ENTRY_CONTAINER) return 32;
    if (e->name_length<5) return 0;
    s=&e->name[e->name_length-5];
    return s[0]=='.' && (s[1]|32)=='e' && (s[2]|32)=='x' && (s[3]|32)=='e' ? 64 : 0;
}

/** Build small document, folder and application silhouettes, plus a
 * truncation mark. The two volumes use the opposite end of this band. */
static int icons(void)
{
    int x,rc=gfx_fill_rect(0,212,400,44,UI_WHITE,GFX_OP_COPY);
    for (x=0; !rc && x<96; x+=32) {
        int y=x==32 ? 215 : 212;
        rc=gfx_fill_rect(x,y,32,228-y,UI_BLACK,GFX_OP_COPY);
        if (!rc) rc=gfx_fill_rect(x+2,y+1,28,227-y,UI_LIGHT,GFX_OP_COPY);
    }
    /* rc is zero (black) here. Passing this byte avoids an invalid
     * register-pair load generated for literal zero by the target compiler. */
    if (!rc) rc=gfx_fill_rect(32,212,12,3,rc,GFX_OP_COPY);
    if (!rc) rc=gfx_fill_rect(68,214,24,2,UI_DARK,GFX_OP_COPY);
    if (!rc) rc=gfx_text(74,218,"EXE",&small);
    if (!rc) rc=gfx_fill_rect(6,218,20,1,rc,GFX_OP_COPY);
    if (!rc) rc=gfx_fill_rect(6,221,14,1,rc,GFX_OP_COPY);
    if (!rc) rc=gfx_text(100,213,"...",&small);
    return rc;
}

int scene_tiles(uint8_t id, const char *message)
{
    static const struct gfx_text_style title={UI_BLACK,UI_WHITE,0,GFX_FONT_6X8};
    struct view *v=&view[id];
    const char *name=strrchr(v->path,'/')+1;
    int x=id*72, y, rc=gfx_fill_rect(x,248,72,8,UI_WHITE,GFX_OP_COPY);
    uint8_t i;
    if (!rc) rc=gfx_text(x+((36-3*strlen(name))&~1),248,name,&title);
    if (!rc) rc=gfx_fill_rect(id*256,336,256,144,UI_WHITE,GFX_OP_COPY);
    if (!rc && message) rc=gfx_text(id*256+4,337,message,&small);
    for (i=0; !rc && i<v->count; ++i) {
        struct kos_ns_entry *e=v->entries+i;
        x=SX(id,i); y=SY(i)+1;
        e->reserved=kind(e);
        rc=gfx_text(x+18,y,e->name,&small);
        if (!rc) rc=gfx_fill_rect(x+4,y,10,6,UI_BLACK,GFX_OP_COPY);
        if (!rc) rc=gfx_fill_rect(x+6,y+1,6,4,1+(e->reserved>>5),GFX_OP_COPY);
    }
    return rc;
}

/** Retain published names as compact tiles, skipping unavailable media. */
static int volumes(void)
{
    static const struct gfx_text_style label = {UI_BLACK,UI_LIGHT,0,GFX_FONT_6X8};
    struct kos_ns_entry entry;
    struct kfs_stat status;
    unsigned int cookie = 0;
    int rc=0, sd, x;
    while (mounted < 2 && (rc = list("/", &cookie, &entry, 1)) > 0) {
        sd = !strcmp(entry.name, "fs");
        if (!sd && strcmp(entry.name, "system")) continue;
        if (stat(sd ? "/fs" : "/system", &status) < 0 ||
            status.type != KFS_TYPE_DIR) continue;
        volume[mounted]=sd ? "/fs" : "/system";
        x = 400 + mounted*48;
        rc = gfx_fill_rect(x,212,48,26,UI_LIGHT,GFX_OP_COPY);
        if (!rc) rc = bitmap(x+8,sd ? card : rom);
        if (!rc) rc = gfx_text(x+(sd ? 18 : 6),230,entry.name,&label);
        if (rc < 0) return rc;
        ++mounted;
    }
    return mounted == 2 ? 0 : rc;
}

/** Foreground drawing is serialized. Keep the first error and skip
 * subsequent primitives. Reset the accumulator at each public entry. */
static int error;
static const struct ui_rect *clip;

/** Draw only the intersection, including partial labels. */
static void tile(int x, int y, int w, int h, int sx, int sy)
{
    struct ui_rect r;
    r.left=x; r.top=y; r.right=x+w; r.bottom=y+h;
    if (!error) error = ui_tile(&r,clip,sx,sy);
}

/** Clamp directly to a known visible clip. */
static void fill(int x, int y, int w, int h, uint8_t ink)
{
    int r = x+w, b = y+h;
    if (x < clip->left) x = clip->left;
    if (y < clip->top) y = clip->top;
    if (r > clip->right) r = clip->right;
    if (b > clip->bottom) b = clip->bottom;
    if (!error && x<r && y<b)
        error = gfx_fill_rect(x,y,r-x,b-y,ink & 3,ink & 4 ? GFX_OP_XOR : GFX_OP_COPY);
}

/** Desktop damage never includes the persistent bar. */
static void background(const struct ui_rect *r)
{
    uint8_t i;
    clip = r;
    if (!error) error = gfx_fill_rect(r->left,r->top,r->right-r->left,
                                       r->bottom-r->top,UI_LIGHT,GFX_OP_COPY);
    if (r->right > 448 && r->left < 496 && r->top < 84)
        for (i=0; i<mounted; ++i) tile(448,22+36*i,48,26,400+48*i,212);
}

/** Signed distances anchor the same decorations on either frame.
 * A negative origin counts from the far edge. A nonpositive extent
 * subtracts from the full dimension. Coordinates remain native pixels. */
static void frame(uint8_t id)
{
    static const int8_t shapes[][5]={
        {0,0,0,1,0}, {0,-1,0,1,0}, {0,1,2,-2,0}, {-2,1,2,-2,0},
        {2,1,-4,10,3}, {2,11,-4,1,0}, {-18,12,2,-13,0},
        {6,3,16,7,0}, {8,4,12,5,3}, {-22,3,16,7,0}, {-20,5,12,4,3},
        {-10,15,2,1,0}, {-12,16,6,1,0}, {-14,17,10,1,0},
        {-10,-5,2,1,0}, {-12,-6,6,1,0}, {-14,-7,10,1,0}
    };
    const struct ui_rect *r=&desk.slot[id].bounds;
    int x=r->left,y=r->top,w=r->right-x,h=r->bottom-y;
    int centre=x+((w/2)&~1);
    uint8_t k;
    const int8_t *p;
    fill(r->right-16,y+12,14,h-13,id==desk.front ? UI_LIGHT : UI_WHITE);
    for (k=0;k<(id==desk.front ? 17 : 7);++k) {
        p=shapes[k];
        fill((p[0]<0 ? r->right : x)+p[0],(p[1]<0 ? r->bottom : y)+p[1],
             (p[2]<=0 ? w : 0)+p[2],(p[3]<=0 ? h : 0)+p[3],p[4]);
    }
    tile(centre-36,y+2,72,8,id*72,248);
    if (id!=desk.front) return;
    fill(r->right-16,thumb.top,14,thumb.size,UI_DARK);
    for (k=3; k<=9; k+=3) {
        fill(x+26,y+k,centre-40-(x+26),1,UI_DARK);
        fill(centre+40,y+k,r->right-26-(centre+40),1,UI_DARK);
    }
}

/** Redraw only the thumb trough. The active slot is unobstructed. */
int scene_thumb(void)
{
    int x=desk.slot[desk.front].bounds.right-16;
    int rc=gfx_fill_rect(x,thumb.start,14,desk.slot[desk.front].bounds.bottom-9-thumb.start,
                         UI_LIGHT,GFX_OP_COPY);
    return rc ? rc : gfx_fill_rect(x,thumb.top,14,thumb.size,UI_DARK,GFX_OP_COPY);
}

/** Toggle the marked foreground. The rest of the row is solid. */
static void highlight(int x, int y, int w, uint8_t ink)
{
    fill(x,y,110,9,7);
    fill(x+110,y,w-110,9,ink);
}

/**
 * Paint one visible icon or change an unobstructed selection.
 *
 * Implementation walkthrough:
 * 1. Locate the item relative to the first visible index.
 * 2. In the grid, copy the icon and label for a repaint or toggle only
 *    the label. Separate dots keep the complete list strip intact.
 * 3. In the list, replace the full row and its type marker directly.
 */
static void item(uint8_t id, uint8_t n, uint8_t invert)
{
    const struct ui_rect *r=&desk.slot[id].bounds;
    struct view *v=&view[id];
    struct kos_ns_entry *e=v->entries+n;
    /* Phase 1. The slot owns the index, geometry and cached strip. */
    uint8_t i=n-v->first;
    int x=r->left+2, y=r->top+12;
    if (v->icons) {
        /* Phase 2. Keep the label centered in its 60-pixel cell. */
        while (i>=v->step) { i-=v->step; y+=27; }
        x+=60*i+6;
        if (!invert) {
            tile(x+8,y+1,32,16,e->reserved,212);
            tile(x,y+18,e->name_length>13 ? 36 : 48,9,SX(id,n)+18,SY(n));
            if (e->name_length>13) tile(x+36,y+18,12,9,100,212);
        }
        if (invert || n==v->selected) fill(x,y+18,48,9,7);
    } else {
        /* Phase 3. The existing selection returns to white. */
        static const struct gfx_text_style rev={UI_WHITE,UI_BLACK,0,GFX_FONT_4X6};
        uint8_t back=n==v->selected ? 3 : 0;
        y+=9*i;
        fill(x,y,r->right-18-x,9,back);
        if (!error) error=gfx_text(x+18,y+1,e->name,back ? &small : &rev);
        fill(x+4,y+1,10,6,3-back);
        fill(x+6,y+2,6,4,back ? 1+(e->reserved>>5) : 2-(e->reserved>>5));
    }
}

/**
 * Implementation walkthrough:
 * 1. Restore frame, background and any status through the visible clip.
 * 2. Group list copies at the 16-row tile boundary. Never expose another
 *    slot's art or copy unused pixels over the scrollbar.
 * 3. Invert the selected row only where it intersects this fragment.
 */
static void paint(uint8_t id, const struct ui_rect *r, uint8_t chrome)
{
    const struct ui_rect *b=&desk.slot[id].bounds;
    struct view *v=&view[id];
    uint8_t i=v->first, end=i+capacity(v), n;
    int x=b->left+2,y=b->top+12,w=b->right-18-x;
    /* Phase 1. A zero count always owns an explicit message tile. */
    clip=r;
    if (chrome) frame(id);
    if (r->bottom<=y || r->right<=x || r->left>=x+w) return;
    if (end>v->count) end=v->count;
    /* Scrolling an unchanged list leaves the same unused area white.
     * Only the old highlight can extend beyond the opaque column. */
    if (!chrome && !v->icons) {
        if (prior_row<v->rows) fill(x+66,y+9*prior_row,w-66,9,UI_WHITE);
    } else {
        n=!v->icons && w==144 && end-i==6 ? 66 : 0;
        fill(x+n,y,w-n,b->bottom-y-1,UI_WHITE);
    }
    if (!v->count) tile(x,y,128,9,id*256,336);
    /* Phase 2. Columns of strips let a single copy cover a whole list. */
    if (v->icons) {
        while (i<end) item(id,i++,0);
    } else {
        while (i<end) {
            n=16-(i&15);
            if (n>end-i) n=end-i;
            tile(x,y+9*(i-v->first),v->path[1]=='f' ? 66 : 110,9*n,SX(id,i),SY(i));
            i+=n;
        }
        /* Phase 3. Selection may intentionally be off screen. */
        if (v->selected>=v->first && v->selected<end)
            highlight(x,y+9*(v->selected-v->first),w,UI_BLACK);
    }
}

/** Paint only damaged background, including the lower view where open.
 * The caller removes any occluding foreground from r first. */
static void repair(const struct ui_rect *r)
{
    struct ui_window *rear=&desk.slot[desk.front^1];
    struct ui_rect parts[4], overlap;
    uint8_t n;
    if (!rear->open || !ui_intersect(&overlap,r,&rear->bounds)) {
        background(r);
        return;
    }
    n=ui_exposed(parts,r,&overlap);
    while (n) background(&parts[--n]);
    paint(desk.front^1,&overlap,1);
}

int scene_move(const struct ui_rect *old)
{
    const struct ui_rect *r=&desk.slot[desk.front].bounds;
    struct ui_rect parts[4];
    uint8_t n;
    error=gfx_copy_rect(old->left,old->top,r->left,r->top,
                        old->right-old->left,old->bottom-old->top);
    n=ui_exposed(parts,old,r);
    while (n) repair(&parts[--n]);
    return error;
}

int scene_scroll(uint8_t id)
{
    struct ui_rect r=desk.slot[id].bounds, parts[4];
    uint8_t n;
    error=0;
    r.left+=2; r.right-=18; r.top+=12; --r.bottom;
    if (id==desk.front) {
        /* The thumb can start near the top of the next scan. Paint the
         * separate trough before submitting the longer client copies. */
        error=scene_thumb();
        if (!error) paint(id,&r,0);
    } else {
        n=ui_exposed(parts,&r,&desk.slot[desk.front].bounds);
        while (n) paint(id,&parts[--n],0);
    }
    return error;
}

int scene_select(uint8_t n)
{
    uint8_t id=desk.front;
    struct view *v=&view[id];
    error=0;
    clip=&desk.slot[id].bounds;
    if (n==v->selected) return 0;
    if (v->selected>=v->first && v->selected<v->first+capacity(v))
        item(id,v->selected,1);
    if (n!=NONE) item(id,n,1);
    v->selected=n;
    return error;
}

int scene_draw(void)
{
    uint8_t back=desk.front^1;
    error=0;
    background(&desktop);
    if (desk.slot[back].open) paint(back,&desk.slot[back].bounds,1);
    if (desk.slot[desk.front].open) paint(desk.front,&desk.slot[desk.front].bounds,1);
    return error;
}

int scene_init(void)
{
    int rc=icons();
    /* A new VIDEO session has no surviving device pixels or slot order. */
    mounted=0;
    volume[0]=volume[1]=0;
    if (!rc) rc=volumes();
    return rc;
}
