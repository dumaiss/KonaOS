/** KView desktop artwork and layout, in native pixels. */
#include "kos.h"
#include "kos/gfx.h"
#include "kos/ui.h"
#include "scene.h"
#include "clients.h"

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

/** Names and metadata stay visible while the scene or glyph code runs.
 * Title and device art occupy the non-visible tail of page zero. */
struct ui_windows desk;
struct view view[FOLDERS];
struct ui_scroll thumb;
uint8_t prior_row;
uint8_t preview_next[FOLDERS];
const char *volume[2];
static uint8_t mounted;
static const struct ui_rect desktop = {0,11,512,212};
static const struct gfx_text_style small = {UI_BLACK,UI_WHITE,0,GFX_FONT_4X6};
/** Two-slot LRU off-screen label atlas shared across up to four windows. */
static struct { uint8_t first, end; } labels[FOLDERS];
static const char *status_msg[FOLDERS];
static uint8_t atlas_owner[2];
static uint8_t atlas_lru;
/** Two long titles of programs fit between the atlas and the sprites. */
#define TITLE_Y 480
static uint8_t title_owner[2], title_last;
#define CARD_LIST 254
#define CELL_X(slot,n) ((slot)*256+(((n)&48)*4))
#define LIST_X(slot,n) ((slot)*256+(((n)&16)*8))
#define SY(n) (336+((n)&15)*9)

/** Return the 256-px off-screen atlas half assigned to window id. */
static uint8_t atlas_of(uint8_t id)
{
    uint8_t slot;
    if (atlas_owner[0]==id) { atlas_lru=1; return 0; }
    if (atlas_owner[1]==id) { atlas_lru=0; return 1; }
    slot=atlas_lru;
    if (atlas_owner[slot]<FOLDERS)
        labels[atlas_owner[slot]].first=labels[atlas_owner[slot]].end=0;
    atlas_owner[slot]=id;
    labels[id].first=labels[id].end=0;
    atlas_lru=slot^1;
    return slot;
}

/** Reserve the record's otherwise unused byte for a private type tile.
 * Directories take precedence over a file extension. */
static uint8_t kind(const struct kos_ns_entry *e)
{
    const char *s;
    if (e->flags & KOS_NS_ENTRY_CONTAINER) return FOLDER_TILE;
    if (e->name_length<5) return DOCUMENT_TILE;
    s=&e->name[e->name_length-5];
    if (s[0]!='.') return DOCUMENT_TILE;
    if ((s[1]|32)=='e' && (s[2]|32)=='x' && (s[3]|32)=='e') return EXE_TILE;
    if ((s[1]|32)=='a' && (s[2]|32)=='p' && (s[3]|32)=='p') return APP_TILE;
    return DOCUMENT_TILE;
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

/** The first two white card pixels stay on the client. This leaves 16
 * pixels for the marker and gap, then 48 for a complete 8.3 name. */
static int list_tile(uint8_t id, uint8_t slot, uint8_t n, uint8_t card)
{
    const struct kos_ns_entry *e=&view[id].entries[n];
    int x=card ? CELL_X(slot,n)-2 : LIST_X(slot,n), y=SY(n);
    int rc=card ? 0 : gfx_fill_rect(x,y,128,9,UI_WHITE,GFX_OP_COPY);
    if (!rc) rc=gfx_text(x+18,y+1,e->name,&small);
    if (!rc) rc=gfx_fill_rect(x+4,y+1,10,6,UI_BLACK,GFX_OP_COPY);
    if (!rc) rc=gfx_fill_rect(x+6,y+2,6,4,1+(e->reserved>>5),GFX_OP_COPY);
    return rc;
}

static int ready(uint8_t id)
{
    struct view *v=&view[id];
    uint8_t slot, n, end;
    int rc=0;
    if (!IS_FOLDER(id)) return 0;
    slot=atlas_of(id);
    /* Phase 1. An empty/error window owns a status strip in its atlas half. */
    if (!v->count) {
        if (labels[id].first==253u) return 0;
        rc=gfx_fill_rect((int)slot*256,336,128,9,UI_WHITE,GFX_OP_COPY);
        if (!rc && status_msg[id]) rc=gfx_text((int)slot*256+4,337,status_msg[id],&small);
        if (!rc) labels[id].first=253u;
        return rc;
    }
    if (v->icons || v->path[1]=='f') {
        /* Phase 2. Names include the terminator. Dots use a separate tile. */
        uint8_t tag=v->icons ? NONE : CARD_LIST;
        if (labels[id].first==tag) return 0;
        /* A card column holds 16 strips. Round up before clearing. */
        rc=gfx_fill_rect(slot*256,336,v->icons ? 256 : ((v->count+15u)/16)*64,
                         144,UI_WHITE,GFX_OP_COPY);
        for (n=0; !rc && n<v->count; ++n) {
            const struct kos_ns_entry *e=v->entries+n;
            if (!v->icons) rc=list_tile(id,slot,n,1);
            else rc=gfx_text_n(CELL_X(slot,n),SY(n)+1,e->name,
                          e->name_length>13 ? 9 : e->name_length-1,&small);
        }
        if (!rc) labels[id].first=tag;
    } else {
        /* Phase 3. Overlapping ranges share exactly their unchanged rows.
         * A shift by 32 has no overlap even though the addresses repeat. */
        end=v->first+v->rows;
        if (end>v->count) end=v->count;
        for (n=v->first; !rc && n<end; ++n)
            if (n<labels[id].first || n>=labels[id].end) rc=list_tile(id,slot,n,0);
        if (!rc) {
            labels[id].first=v->first;
            labels[id].end=end;
        }
    }
    return rc;
}

int scene_tiles(uint8_t id, const char *message)
{
    static const struct gfx_text_style title={UI_BLACK,UI_WHITE,0,GFX_FONT_6X8};
    struct view *v=&view[id];
    const char *name=strrchr(v->path,'/')+1;
    int x=id*72,rc=gfx_fill_rect(x,248,72,8,UI_WHITE,GFX_OP_COPY);
    uint8_t i;
    labels[id].first=labels[id].end=0;
    status_msg[id]=message;
    if (!rc) rc=gfx_text(x+((36-3*strlen(name))&~1),248,name,&title);
    for (i=0;i<v->count;++i) v->entries[i].reserved=kind(v->entries+i);
    return rc ? rc : ready(id);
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

void scene_title(uint8_t id)
{
    if (title_owner[0]==id) title_owner[0]=NONE;
    if (title_owner[1]==id) title_owner[1]=NONE;
}

/** Copy a program's title centred on the bar. Show the characters that
 * fit between the box areas. Return half the pixels used, always even. */
static int long_title(uint8_t id, int centre, int y, int width)
{
    static const struct gfx_text_style style={UI_BLACK,UI_WHITE,0,GFX_FONT_6X8};
    const char *text=window[id-FOLDERS].title;
    uint8_t n=strlen(text),strip=title_owner[1]==id,room;
    int half;
    if (!n) return 0;
    if (title_owner[strip]!=id) {
        strip=title_last^1;
        if (!error) error=gfx_fill_rect(0,TITLE_Y+8*strip,512,8,UI_WHITE,GFX_OP_COPY);
        if (!error) error=gfx_text(0,TITLE_Y+8*strip,text,&style);
        title_owner[strip]=id;
    }
    title_last=strip;
    room=(width-60)/6;
    if (n>room) n=room;
    half=(3*n+1)&~1;
    tile(centre-half,y+2,2*half,8,0,TITLE_Y+8*strip);
    return half;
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
    int centre=x+((w/2)&~1),half=36;
    uint8_t k,own=IS_FOLDER(id),last=id==desk.front ? 17 : 7;
    const int8_t *p;
    /* A program's window has no gutter, scrollbar or full box yet. */
    if (own) fill(r->right-16,y+12,14,h-13,id==desk.front ? UI_LIGHT : UI_WHITE);
    else if (last==17) last=9;
    for (k=0;k<last;++k) {
        if (k==6 && !own) continue;
        p=shapes[k];
        fill((p[0]<0 ? r->right : x)+p[0],(p[1]<0 ? r->bottom : y)+p[1],
             (p[2]<=0 ? w : 0)+p[2],(p[3]<=0 ? h : 0)+p[3],p[4]);
    }
    if (own) tile(centre-36,y+2,72,8,id*72,248);
    else half=long_title(id,centre,y,w);
    if (id!=desk.front) return;
    if (own) fill(r->right-16,thumb.top,14,thumb.size,UI_DARK);
    for (k=3; k<=9; k+=3) {
        fill(x+26,y+k,centre-half-4-(x+26),1,UI_DARK);
        fill(centre+half+4,y+k,r->right-26-(centre+half+4),1,UI_DARK);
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

void icon_cell(uint8_t id, uint8_t n, int *x, int *y)
{
    const struct ui_rect *r=&desk.slot[id].bounds;
    const struct view *v=&view[id];
    uint8_t i=n-v->first;
    *y=r->top+12;
    while (i>=v->step) { i-=v->step; *y+=27; }
    *x=r->left+4+50*i;
}

/** Draw one visible icon and label or invert an existing label. */
static void icon(uint8_t id, uint8_t slot, uint8_t n, uint8_t invert)
{
    const struct view *v=&view[id];
    const struct kos_ns_entry *e=v->entries+n;
    int x,y;
    icon_cell(id,n,&x,&y);
    if (!invert) {
        tile(x+8,y+1,32,16,e->reserved&~1,212);
        tile(x,y+18,e->name_length>13 ? 36 : 48,9,CELL_X(slot,n),SY(n));
        if (e->name_length>13) tile(x+36,y+18,12,9,100,212);
    }
    if (invert || n==v->selected) fill(x,y+18,48,9,7);
}

/** Change only existing row pixels so a posted preview stays intact. */
static void selection(uint8_t id, uint8_t n, uint8_t ink)
{
    const struct ui_rect *r=&desk.slot[id].bounds;
    if (view[id].icons) icon(id,0,n,1);
    else highlight(r->left+2,r->top+12+9*(n-view[id].first),
                   r->right-r->left-20,ink);
}

static void paint(uint8_t id, const struct ui_rect *r, uint8_t chrome)
{
    const struct ui_rect *b=&desk.slot[id].bounds;
    struct view *v=&view[id];
    uint8_t slot, i, end, n, card;
    int x=b->left+2,y=b->top+12,w=b->right-18-x;
    /* Phase 1. A zero count always owns an explicit message tile. */
    clip=r;
    if (chrome) frame(id);
    if (!IS_FOLDER(id)) {
        fill(x,y,b->right-2-x,b->bottom-y-1,UI_WHITE);
        return;
    }
    slot=atlas_of(id);
    i=v->first;
    end=i+capacity(v);
    card=labels[id].first==CARD_LIST;
    if (r->bottom<=y || r->right<=x || r->left>=x+w) return;
    if (end>v->count) end=v->count;
    /* Scrolling an unchanged list leaves the same unused area white.
     * Only the old highlight can extend beyond the opaque column. */
    if (!chrome && !v->icons) {
        if (prior_row<v->rows) {
            if (card) fill(x,y+9*prior_row,2,9,UI_WHITE);
            fill(x+66,y+9*prior_row,w-66,9,UI_WHITE);
        }
    } else {
        fill(x,y,w,b->bottom-y-1,UI_WHITE);
    }
    if (!v->count) tile(x,y,128,9,slot*256,336);
    /* Phase 2. Columns of strips let a single copy cover a whole list. */
    if (v->icons) {
        while (i<end) icon(id,slot,i++,0);
    } else {
        while (i<end) {
            n=16-(i&15);
            if (n>end-i) n=end-i;
            if (card) tile(x+2,y+9*(i-v->first),64,9*n,CELL_X(slot,i),SY(i));
            else tile(x,y+9*(i-v->first),110,9*n,LIST_X(slot,i),SY(i));
            i+=n;
        }
        /* Phase 3. Selection may intentionally be off screen. */
        if (v->selected>=v->first && v->selected<end)
            highlight(x,y+9*(v->selected-v->first),w,UI_BLACK);
    }
}

/** Paint damaged background and all open windows at or below z-order idx. */
static void repair_from(int8_t idx, const struct ui_rect *r)
{
    struct ui_rect parts[4], overlap;
    uint8_t w, n;
    if (idx<0) {
        background(r);
        return;
    }
    w=desk.order[idx];
    if (!desk.slot[w].open || !ui_intersect(&overlap,r,&desk.slot[w].bounds)) {
        repair_from(idx-1,r);
        return;
    }
    n=ui_exposed(parts,r,&overlap);
    while (n) repair_from(idx-1,&parts[--n]);
    if (!error) error=ready(w);
    if (!error) paint(w,&overlap,1);
}

int scene_move(const struct ui_rect *old)
{
    const struct ui_rect *r=&desk.slot[desk.front].bounds;
    struct ui_rect parts[4];
    uint8_t n, k;
    error=gfx_copy_rect(old->left,old->top,r->left,r->top,
                        old->right-old->left,old->bottom-old->top);
    n=ui_exposed(parts,old,r);
    while (n) repair_from((int8_t)desk.count-2,&parts[--n]);
    for (k=0; k+1<desk.count; ++k) {
        uint8_t w=desk.order[k];
        if (IS_FOLDER(w)) preview_next[w]=view[w].first;
    }
    return error;
}

int scene_damage(const struct ui_rect *r)
{
    struct ui_rect overlap;
    uint8_t w;
    error=0;
    repair_from((int8_t)desk.count-1,r);
    for (w=0; w<FOLDERS; ++w)
        if (desk.slot[w].open && ui_intersect(&overlap,r,&desk.slot[w].bounds))
            preview_next[w]=view[w].first;
    return error;
}

static void scroll_clipped(uint8_t above, uint8_t id, const struct ui_rect *r)
{
    struct ui_rect parts[4];
    uint8_t n;
    if (above>=desk.count) {
        paint(id,r,0);
        return;
    }
    n=ui_exposed(parts,r,&desk.slot[desk.order[above]].bounds);
    while (n) scroll_clipped(above+1,id,&parts[--n]);
}

int scene_scroll(uint8_t id)
{
    struct ui_rect r=desk.slot[id].bounds;
    uint8_t pos;
    error=ready(id);
    if (error) return error;
    preview_next[id]=view[id].first;
    r.left+=2; r.right-=18; r.top+=12; --r.bottom;
    if (id==desk.front) {
        error=scene_thumb();
        if (!error) paint(id,&r,0);
    } else {
        for (pos=0; pos<desk.count && desk.order[pos]!=id; ++pos) ;
        scroll_clipped(pos+1,id,&r);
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
        selection(id,v->selected,UI_WHITE);
    if (n!=NONE) selection(id,n,UI_BLACK);
    v->selected=n;
    return error;
}

int scene_draw(void)
{
    uint8_t i, k;
    for (i=0; i<FOLDERS; ++i)
        preview_next[i]=desk.slot[i].open ? view[i].first : NONE;
    error=0;
    background(&desktop);
    for (k=0; !error && k<desk.count; ++k) {
        uint8_t w=desk.order[k];
        error=ready(w);
        if (!error) paint(w,&desk.slot[w].bounds,1);
    }
    return error;
}

int scene_init(void)
{
    int rc=icons();
    /* A new VIDEO session has no surviving device pixels or slot order. */
    mounted=0;
    volume[0]=volume[1]=0;
    atlas_owner[0]=atlas_owner[1]=NONE;
    atlas_lru=0;
    title_owner[0]=title_owner[1]=NONE;
    if (!rc) rc=volumes();
    return rc;
}
