/* Bounded native window geometry and capture against a byte-pair XOR plane. */
#include "kos/ui.h"
#include "kos/gfx.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static unsigned char image[212][256];
static unsigned short src_x,src_y,dst_x,dst_y,width,height;
int gfx_fill_rect(uint16_t x,uint16_t y,uint16_t w,uint16_t h,gfx_color_t c,enum gfx_op op)
{
    assert(!(x%2 || w%2) && x+w<=512 && y+h<=212 && c==3 && op==GFX_OP_XOR);
    for(int j=y;j<y+h;j++)for(int i=x;i<x+w;i+=2)image[j][i/2]^=3;
    return 0;
}
int gfx_copy_rect(uint16_t x,uint16_t y,uint16_t a,uint16_t b,uint16_t w,uint16_t h)
{
    src_x=x;src_y=y;dst_x=a;dst_y=b;width=w;height=h;
    return 0;
}
int gfx_set_palette(uint8_t first,uint8_t count,const struct gfx_rgb *p)
{
    (void)first;(void)count;(void)p;return 0;
}
static int inside(const struct ui_rect *r,int x,int y)
{
    return x>=r->left && x<r->right && y>=r->top && y<r->bottom;
}
static void clips(void)
{
    struct ui_rect a={8,4,24,12},r[4];
    for(int i=-6;i<=30;i+=2)for(int j=-3;j<=15;++j) {
        struct ui_rect b={i,j,i+12,j+6};
        int n=ui_exposed(r,&a,&b);
        assert(n>=0 && n<=4);
        for(int y=0;y<22;y++)for(int x=0;x<44;x++) {
            int k=0;
            for(int z=0;z<n;z++)k+=inside(r+z,x,y);
            assert(k==(inside(&a,x,y) && !inside(&b,x,y)));
        }
    }
    struct ui_rect b={14,7,26,15};
    assert(!ui_tile(&a,&b,102,224));
    assert(src_x==108 && src_y==227 && dst_x==14 && dst_y==7 && width==10 && height==5);
}
static void check(const struct ui_rect *r)
{
    for(int y=0;y<212;y++)for(int x=0;x<512;x+=2) {
        int border=r && inside(r,x,y) && (x==r->left || x==r->right-2 ||
                                           y==r->top || y==r->bottom-1);
        assert(image[y][x/2]==(border ? 3 : 0));
    }
}
static void scrolls(void)
{
    struct ui_scroll s;
    struct ui_event e={0};
    for (int t=0;t<256;t++) for(int h=5;h<=212;h++) {
        for(int v=1;v<=255;v+=7) {
            ui_scroll_set(&s,0,h,v,t,0);
            int size=t<=v ? h : h*v/t;
            if(size<4) size=4;
            assert(s.size==size && !s.top && !s.tracking);
            if(t>v) {
                ui_scroll_set(&s,0,h,v,t,t-v);
                assert(s.top+s.size==h);
            }
        }
    }
    for (int t=1;t<=32;++t) for(int v=1;v<t;v++) {
        for(int k=0;k<=t-v;++k) {
            ui_scroll_set(&s,58,38,v,t,k);
            int y=s.top;
            e.present=1;e.buttons=e.pressed=1;e.y=y+s.size-1;
            assert(!ui_scroll_event(&s,&e) && s.tracking);
            e.pressed=0;e.y=211;
            assert(!ui_scroll_event(&s,&e) && s.top+s.size==96 && s.offset==k);
            e.y=y+s.size-1;e.buttons=0;
            assert(!ui_scroll_event(&s,&e) && s.top==y && s.offset==k && !s.tracking);
        }
    }
    for(int i=0;i<5;i++) {
        ui_scroll_set(&s,58,38,6,32,13);
        int y=s.top;
        e=(struct ui_event){.present=1,.buttons=1,.pressed=1,.y=58};
        assert(ui_scroll_event(&s,&e)==-1 && !s.tracking);
        e.y=95;assert(ui_scroll_event(&s,&e)==1 && !s.tracking);
        e.y=y+1;assert(!ui_scroll_event(&s,&e) && s.tracking);
        e.pressed=0;e.y=0;assert(!ui_scroll_event(&s,&e) && s.top==58 && s.offset==13);
        e.y=211;e.buttons=0;
        if (i==0) e.key=KEY_ESC;
        if (i==1) e.pressed=2;
        if (i==2) e.present=0;
        if (i==3) e.buttons=2;
        assert(!ui_scroll_event(&s,&e) && !s.tracking);
        assert(s.offset==(i==4 ? 26 : 13) && s.top==(i==4 ? 89 : y));
    }
    puts("bounded proportions, grab/return, release at endpoint, three cancellation causes");
}
int main(void)
{
    struct ui_windows d={0};
    struct ui_rect a={64,38,228,105}, b={176,74,340,141};
    struct ui_event e={0};
    clips();
    scrolls();
    assert(ui_target(&d,80,50)==UI_DESKTOP);
    ui_window_open(&d,0,&a);ui_window_open(&d,1,&b);
    for(int y=0;y<212;y++)for(int x=0;x<512;x++)
        assert(ui_target(&d,x,y)==(inside(&b,x,y)?1:inside(&a,x,y)?0:UI_DESKTOP));
    assert(ui_part(&d.slot[1],1,182,77)==UI_CLOSE);
    assert(ui_part(&d.slot[1],0,182,77)==UI_TITLE);
    assert(ui_part(&d.slot[1],1,332,83)==UI_FULL);
    assert(ui_part(&d.slot[1],1,334,83)==UI_TITLE);
    assert(ui_part(&d.slot[1],1,321,86)==UI_CONTENT);
    assert(ui_part(&d.slot[1],1,322,86)==0);
    assert(ui_part(&d.slot[1],1,324,86)==UI_UP);
    assert(ui_part(&d.slot[1],1,337,139)==UI_DOWN);
    assert(ui_part(&d.slot[1],1,330,94)==UI_TRACK);
    assert(ui_part(&d.slot[1],0,330,94)==0);
    ui_window_back(&d,0);assert(d.front==0 && ui_target(&d,180,80)==0);
    ui_window_focus(&d,1);
    for(int i=0;i<4;i++) {
        e.present=e.buttons=e.pressed=1;e.x=240;e.y=80;
        assert(!ui_title_event(&d,&e,1000));
        e.pressed=0;e.x=511;e.y=211;
        assert(!ui_title_event(&d,&e,0));
        assert(d.pending.right==512 && d.pending.bottom==212);check(&d.pending);
        e.x=0;e.y=0;
        assert(!ui_title_event(&d,&e,0));
        assert(d.pending.left==0 && d.pending.top==11);check(&d.pending);
        e.buttons=0;
        if(i==0)e.key=KEY_ESC;
        if(i==1)e.present=0;
        if(i==2)e.pressed=MOUSE_RIGHT;
        assert(ui_title_event(&d,&e,0)==(i==3 ? UI_MOVED : 0));
        assert(!d.tracking && !d.outline);check(0);
        assert(!memcmp(&d.slot[1].bounds,i==3?&d.pending:&b,sizeof b));
        memset(&e,0,sizeof e);
    }
    ui_window_full(&d);assert(d.slot[1].full && d.slot[1].bounds.right==512);
    ui_window_full(&d);assert(!memcmp(&d.slot[1].bounds,&d.pending,sizeof b));
    e.present=1;e.pressed=1;e.x=66;e.y=16;
    assert(!ui_title_event(&d,&e,0xfffffff0UL));
    e.x+=3;e.y+=2;
    assert(ui_title_event(&d,&e,100)==UI_FULL);
    assert(!ui_title_event(&d,&e,110));
    assert(!ui_title_event(&d,&e,20500));
    ui_window_back(&d,1);assert(d.front==0 && !d.slot[1].open);
    ui_window_back(&d,1);assert(ui_target(&d,80,50)==UI_DESKTOP);
    puts("361 cover positions, all 108544 hits, clipped tile, XOR and title capture");
}
