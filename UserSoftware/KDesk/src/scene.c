/** Frames, background and the order of the windows. */
#include "desk.h"

struct program_window window[WINDOWS+1];
uint8_t bar_stale;

/** Fixed arrow. G6 crops the footprint beyond its top-left hot pair. */
static const uint8_t arrow[64]={
    0x80,0xc0,0xa0,0x90,0x88,0x84,0x82,0x81,0x80,0x80,0x87,0x92,0xa9,0xc9,0x84,0x07,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x40,0xc0,0x00,0x00,0x00,0x80,0x80,
    0x00,0x00,0x40,0x60,0x70,0x78,0x7c,0x7e,0x7f,0x7f,0x78,0x6c,0x46,0x06,0x03,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x00,0x00,0x00,0x00,0x00,0x00,
};
static const uint8_t glass[64]={
    255,129,129,129,66,36,24,24,24,24,36,66,129,129,129,255,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,126,126,0,0,0,0,0,0,0,24,60,126,102,0,0
};

void scene_pointer(uint8_t busy)
{
    const uint8_t *p=busy ? glass : arrow;
    (void)gfx_pointer_shape2(p,UI_OUTLINE,p+32,UI_WHITE);
}

/** Colours 4 to 7 are for texts, and the scrollbar needs filled arrows. */
int scene_init(void)
{
    static const struct gfx_rgb accents[4]={{146,0,0},{0,36,182},{146,219,255},{255,182,146}};
    static const uint8_t up[8]={0x00,0x08,0x1c,0x3e,0x3e,0x00,0x00,0x00};
    static const uint8_t down[8]={0x00,0x00,0x3e,0x3e,0x1c,0x08,0x00,0x00};
    /* Folders in lists, and menus that open beside another. */
    static const uint8_t right[8]={0x20,0x30,0x38,0x3c,0x38,0x30,0x20,0x00};
    static const uint8_t left[8]={0x04,0x0c,0x1c,0x3c,0x1c,0x0c,0x04,0x00};
    static const uint8_t small[6]={0x08,0x0c,0x0e,0x0c,0x08,0x00};
    int rc=ui_palette();
    if (!rc) rc=gfx_set_palette(4,4,accents);
    if (!rc) rc=gfx_font_set_glyph(GFX_FONT_6X8,0x1e,up);
    if (!rc) rc=gfx_font_set_glyph(GFX_FONT_6X8,0x1f,down);
    if (!rc) rc=gfx_font_set_glyph(GFX_FONT_6X8,0x10,right);
    if (!rc) rc=gfx_font_set_glyph(GFX_FONT_6X8,0x11,left);
    if (!rc) rc=gfx_font_set_glyph(GFX_FONT_4X6,0x10,small);
    return rc;
}

/** The title lies centred on three stripes, which leave room for it and for
 * the box. A window behind others shows neither. */
static void title(uint8_t i)
{
    const struct ui_rect *r=&desk.slot[i].bounds;
    int x=r->left,y=r->top,w=r->right-x,centre,half;
    const char *s=window[i].title;
    uint8_t n=strlen(s),front=i==desk.front,k,room=(uint16_t)(w-76)/6;
    int end=r->right-4;
    uint8_t dialog=(window[i].flags & KV_DIALOG)!=0;
    if (dialog) {
        ++y;
        end-=2;
    }
    if (n>room) n=room;
    half=(3*n+1) & ~1;
    centre=x+((w>>1) & ~1);
    fill(x+2,y+1,w-4,TITLE_HEIGHT-2,UI_WHITE);
    if (front && dialog) {
        for (k=3; k<=9; k+=3) {
            fill(x+6,y+k,(n ? centre-half-4 : end)-(x+6),1,UI_DARK);
            if (n) fill(centre+half+4,y+k,end-(centre+half+4),1,UI_DARK);
        }
    } else if (front) {
        frame(x+10,y+2,16,8,1,UI_BLACK);
        if (window[i].flags & KV_SIZABLE) {
            end-=26;
            frame(end+4,y+2,16,8,1,UI_BLACK);
            fill(end+4,y+6,10,1,UI_BLACK);
            fill(end+12,y+2,2,4,UI_BLACK);
        }
        for (k=3; k<=9; k+=3) {
            fill(x+4,y+k,4,1,UI_DARK);
            fill(x+28,y+k,(n ? centre-half-4 : end)-(x+28),1,UI_DARK);
            if (n) fill(centre+half+4,y+k,end-(centre+half+4),1,UI_DARK);
            if (end!=r->right-4) fill(r->right-8,y+k,4,1,UI_DARK);
        }
    }
    text(centre-half,y+2,s,n,front ? UI_BLACK : UI_DARK,UI_WHITE,GFX_FONT_6X8);
}

static void paint(uint8_t i, const struct ui_rect *r)
{
    const struct ui_rect *b=&desk.slot[i].bounds;
    int x=b->left,y=b->top,w=b->right-x,h=b->bottom-y;
    uint8_t side=window[i].flags & KV_DIALOG ? 2 : 1,title_end=TITLE_HEIGHT+side-1;
    clip=r;
    if (desk.slot[i].full) fill(x,y,w,h,UI_WHITE);
    else {
        if (r->top<y+title_end) {
            title(i);
            fill(x,y+title_end-1,w,1,UI_BLACK);
        }
        frame(x,y,w,h,side,UI_BLACK);
        fill(x+(side<<1),y+title_end,w-(side<<2),h-title_end-side,UI_WHITE);
        if (r->bottom<=y+title_end) return;
    }
    if (window[i].records && !page_map(i)) {
        widget_all(i);
        page_unmap();
    }
}

/* --- Icons ------------------------------------------------------------------ */

#define ICON_X 474
static const int icon_y[ICONS]={18,48};

uint8_t scene_icon(int x, int y)
{
    uint8_t i;
    for (i=0; i<ICONS; ++i)
        if (x>=ICON_X-8 && x<ICON_X+34 && y>=icon_y[i] && y<icon_y[i]+22) return i;
    return NONE;
}

/** The card and the chip with the system, below each its name. */
static void icons(void)
{
    static const char *const label[ICONS]={"/fs","/system"};
    uint8_t i,k,n;
    int x=ICON_X,y;
    for (i=0; i<ICONS; ++i) {
        y=icon_y[i];
        if (clip->right<=x-8 || clip->bottom<=y || clip->top>=y+22) continue;
        frame(x,y,26,14,1,UI_BLACK);
        fill(x+2,y+1,22,12,i ? UI_DARK : UI_WHITE);
        if (i) {
            for (k=0; k<3; ++k) {
                fill(x-4,y+3+3*k,4,1,UI_BLACK);
                fill(x+26,y+3+3*k,4,1,UI_BLACK);
            }
            fill(x+6,y+3,4,2,UI_WHITE);
        } else {
            fill(x+2,y+1,22,5,UI_DARK);
            for (k=0; k<4; ++k) fill(x+4+4*k,y+2,2,3,UI_WHITE);
            fill(x+22,y,4,2,UI_LIGHT);
            fill(x+20,y+1,2,1,UI_BLACK);
            fill(x+6,y+8,14,1,UI_BLACK);
            fill(x+6,y+10,10,1,UI_BLACK);
        }
        n=strlen(label[i]);
        text(x+13-2*n+1 & ~1,y+16,label[i],n,UI_BLACK,UI_LIGHT,GFX_FONT_4X6);
    }
}

/** Paint background and all open windows at or below this place in the
 * order, each only where it is visible. */
static void repair(int8_t k, const struct ui_rect *r)
{
    struct ui_rect parts[4],overlap;
    uint8_t n;
    for (;; --k) {
        if (k<0) {
            clip=r;
            fill(r->left,r->top,r->right-r->left,r->bottom-r->top,UI_LIGHT);
            icons();
            return;
        }
        if (ui_intersect(&overlap,r,&desk.slot[desk.order[k]].bounds)) break;
    }
    n=exposed(parts,r,&overlap);
    while (n) repair(k-1,&parts[--n]);
    paint(desk.order[k],&overlap);
}

void scene_damage(const struct ui_rect *r)
{
    repair((int8_t)desk.count-1,r);
}

void scene_draw(void)
{
    scene_damage(&desktop);
}

void scene_title(uint8_t i)
{
    struct ui_rect r=desk.slot[i].bounds;
    if (!desk.slot[i].open) return;
    if (!bar_stale) bar_stale=1;
    if (desk.slot[i].full) return;
    r.bottom=r.top+TITLE_HEIGHT+((window[i].flags & KV_DIALOG)!=0);
    scene_damage(&r);
}

void scene_move(const struct ui_rect *old)
{
    const struct ui_rect *r=&desk.slot[desk.front].bounds;
    struct ui_rect parts[4];
    uint8_t n;
    clip=&desktop;
    copy(old->left,old->top,r->left,r->top,old->right-old->left,old->bottom-old->top);
    n=exposed(parts,old,r);
    while (n) repair((int8_t)desk.count-2,&parts[--n]);
}

void scene_size(const struct ui_rect *old)
{
    const struct ui_rect *r=&desk.slot[desk.front].bounds;
    struct ui_rect parts[4];
    uint8_t n=exposed(parts,old,r);
    window[desk.front].tell_size=1;
    if (!bar_stale) bar_stale=1;
    list_resized(desk.front);
    while (n) scene_damage(&parts[--n]);
    scene_damage(r);
}

void scene_full(void)
{
    struct frame *s=desk.slot+desk.front;
    struct ui_rect old=s->bounds;
    s->full^=1;
    s->bounds=s->full ? desktop : s->saved;
    scene_size(&old);
}

/** A window that gained or lost the front, with unchanged surroundings. */
static void depth(uint8_t i)
{
    scene_title(i);
    widget_active(i);
}

static void raise(uint8_t i)
{
    uint8_t old=desk.front,any=desk.count,k,covered=0;
    struct ui_rect r;
    if (!desk.slot[i].open) {
        window_front(i);
        if (window[i].menus) bar_stale=2;
        window[i].minimized=0;
        window[i].tell_size=1;
        covered=1;
    } else {
        if (old==i) return;
        for (k=desk.count; desk.order[--k]!=i; )
            covered|=ui_intersect(&r,&desk.slot[i].bounds,&desk.slot[desk.order[k]].bounds);
        window_front(i);
    }
    if (!bar_stale) bar_stale=1;
    if (any && !desk.slot[i].full) depth(old);
    if (covered) scene_damage(&desk.slot[i].bounds);
    else depth(i);
}

/** Windows of the same program cannot be used below a modal one. Several of
 * those keep their order, and a new one comes above all. */
void scene_raise(uint8_t i)
{
    uint8_t order[WINDOWS],n=desk.count,j,k;
    uint8_t fresh=!desk.slot[i].open && (window[i].flags & KV_MODAL);
    memcpy(order,desk.order,sizeof order);
    raise(i);
    if (fresh) return;
    for (j=0; j<n; ++j) {
        k=order[j];
        if (k!=i && window[k].owner==window[i].owner && (window[k].flags & KV_MODAL)) raise(k);
    }
}

void scene_back(uint8_t close)
{
    uint8_t i=desk.front;
    window_back(close);
    if (!bar_stale) bar_stale=1;
    scene_damage(&desk.slot[i].bounds);
    if (desk.count && desk.front!=i) depth(desk.front);
}
