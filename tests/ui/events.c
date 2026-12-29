/* Scripted controls plus the actual shared SDK decoder in both variants. */
#include "kos/ui.h"
#include "kos/gfx.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const unsigned char *bytes;
static int remaining, last, calls, sample;
static const char *reference;
static struct ui_menu m;
static struct ui_event e;
static const struct ui_item rows[] = {
    {"One", 11, 0}, {0, 0, 0}, {"Two", 12, 1}, {"Three", 13, 0}
};
static const struct ui_heading bar[] = {
    {0, rows, 4, 36, 64, 4}, {"B", rows + 2, 40, 18, 64, 1}
};
static const struct ui_rect face = {2, 2, 30, 20};

int keyboard_getc(int h) {
    assert(h == 37);
    ++calls;
    if (!remaining) return last;
    --remaining;
    return *bytes++;
}
int console_read(char *out, unsigned int count) {
    assert(count == 1);
    if (!*reference) return 0;
    *out = *reference++;
    return 1;
}
static void feed(const char *s, int length, int result) {
    bytes = (const unsigned char *)s;
    remaining = length;
    calls = 0;
    last = result;
}
static void decoder(void) {
    const char *s = "A\033[B\033[A\033[C\033[D\033OP\033[21~\033[99~\033x\033";
    int a, b;
    ui_keys_begin(37);
    reference = s;
    feed(s, strlen(s), -KOS_EAGAIN);
    do {
        a = key_pending();
        if (a > 0) a = key_poll();
        b = ui_key_poll();
        assert(a == b);
    } while (b);
    feed("\0\0\0\0\0\0\0\0\033[A", 11, -KOS_EAGAIN);
    assert(!ui_key_poll() && calls == 10 && remaining == 1);
    assert(ui_key_poll() == KEY_UP);
    feed("\0\0\0\0\0\0\0\0\0\0", 10, -KOS_EAGAIN);
    assert(!ui_key_poll() && calls == 9 && remaining == 1);
    feed("\033[", 2, -KOS_EIO);
    assert(ui_key_poll() == -KOS_EIO);
    feed("D", 1, -KOS_EAGAIN);
    assert(ui_key_poll() == KEY_LEFT);
    feed("\033", 1, -KOS_EIO);
    assert(ui_key_poll() == -KOS_EIO);
    feed("\033x", 2, -KOS_EAGAIN);
    assert(ui_key_poll() == KEY_ESC);
    ui_keys_begin(37);
    assert(!ui_key_poll());
    feed("\033O", 2, -KOS_EAGAIN);
    assert(!ui_key_poll());
    feed("P", 1, -KOS_EAGAIN);
    assert(ui_key_poll() == KEY_F1);
}
int gfx_upload_begin(uint16_t x,uint16_t y,uint16_t w,uint16_t h) {
    return x!=10 || y!=1 || w!=24 || h!=9 ? -1 : 0;
}
int gfx_upload_write(const void *p,uint16_t n) { assert(p); return n; }
int gfx_upload_end(void) { return 0; }
int gfx_fill_rect(uint16_t x,uint16_t y,uint16_t w,uint16_t h,
                  gfx_color_t c,enum gfx_op op) {
    assert(x+w<=512 && y+h<=212 && c<=3 && op<=GFX_OP_XOR);
    return 0;
}
int gfx_set_palette(uint8_t first,uint8_t count,const struct gfx_rgb *p) {
    (void)first; (void)count; (void)p; return 0;
}
int gfx_copy_rect(uint16_t x,uint16_t y,uint16_t u,uint16_t v,uint16_t w,uint16_t h) {
    assert(x==u && x+w<=512 && y+h<=468 && v+h<=468);
    assert(y==256 || v==256);
    return 0;
}
int gfx_text(uint16_t x,uint16_t y,const char *t,const struct gfx_text_style *s) {
    assert(x+6*strlen(t)<=512 && y+8<=212 && s);
    return 0;
}
int kos_input_wait(uint8_t tag, uint8_t pointer)
{
    assert(tag == 37);
    if (pointer) ++sample;
    return 0;
}
int mouse_track(struct mouse *p) {
    if (sample < 0) return -KOS_EIO;
    if (!sample) return 0;
    if (sample == 2) {
        /* Release and repress while the initial and final state are held. */
        p->pressed = p->released = p->buttons = 1;
        return 1;
    }
    p->pressed=3; p->buttons=1; p->wheel=-3; p->present=1; ++p->x; return 1;
}
static int event(int key,int x,int y,int held,int pressed,int released,int present) {
    e=(struct ui_event){key,x,y,0,1,present,held,pressed,released};
    return ui_menu_event(&m,&e,bar);
}
#define send(k,x,y,b,p,r) event(k,x,y,b,p,r,1)
#define key(k) event(k,0,0,0,0,0,0)
#define click(x,y) send(0,x,y,0,1,1)
#define used UI_CONSUMED
static int modal(int key,int down,int press,int present,int x) {
    e=(struct ui_event){key,x,6,0,1,present,down,press,!down};
    return ui_dialog_event(&m,&e,&face);
}
static void input_errors(void) {
    struct mouse mouse = {0};
    struct ui_event prior;
    memset(&prior, 0x5a, sizeof prior);
    memcpy(&e, &prior, sizeof e);
    sample=-1;
    feed("x", 1, -KOS_EAGAIN);
    assert(ui_poll(&mouse, &e)==-KOS_EIO);
    assert(!calls && remaining==1 && !memcmp(&e, &prior, sizeof e));
    sample=1;
    feed("", 0, -KOS_EIO);
    assert(ui_poll(&mouse, &e)==-KOS_EIO);
    assert(calls==1 && !memcmp(&e, &prior, sizeof e));
    assert(mouse.x==1 && mouse.pressed==3 && mouse.wheel==-3);
    sample=2;
    feed("", 0, -KOS_EAGAIN);
    assert(ui_poll(&mouse, &e)==1);
    assert(e.buttons==1 && e.pressed==1 && e.released==1);
    assert(!mouse.pressed && !mouse.released);
    sample=0;
}

static void context_arrows(void) {
    int arrow, focused, failures=0;
    for (arrow=KEY_LEFT; arrow<=KEY_RIGHT; ++arrow) {
        for (focused=0; focused<=1; ++focused) {
            int row, after, command;
            assert(send(0,90,100,0,2,2)==used);
            if (focused) assert(key(KEY_DOWN)==used);
            row=m.row;
            assert(key(arrow)==used && m.open==bar && m.context==bar);
            after=m.row;
            command=key('\r');
            fprintf(stderr,"context arrow=%d row=%d after=%d Enter=%d\n",
                    arrow,row,after,command);
            if (row!=after || command!=(focused ? 11 : used) ||
                (m.open!=0)==focused) ++failures;
            if (m.open) assert(key(KEY_ESC)==used);
        }
    }
    assert(failures==0);
}

static void editor(void)
{
    struct { char draft[124]; unsigned char canary; } field = {{0}, 0x5a};
    unsigned int i;
    assert(ui_edit_key(field.draft, 123, KEY_DELETE) == UI_EDIT_IDLE);
    for (i = 0; i < 123; ++i)
        assert(ui_edit_key(field.draft, 123, i % 2 ? '"' : ' ') == UI_EDIT_CHANGED);
    assert(ui_edit_key(field.draft, 123, 'Z') == -KOS_ENOSPC);
    assert(strlen(field.draft) == 123 && field.canary == 0x5a);
    assert(ui_edit_key(field.draft, 123, '\r') == UI_EDIT_ACCEPT);
    assert(ui_edit_key(field.draft, 123, KEY_ESC) == UI_EDIT_CANCEL);
    assert(ui_edit_key(field.draft, 123, KEY_DELETE) == UI_EDIT_CHANGED);
    assert(ui_edit_key(field.draft, 123, 'Z') == UI_EDIT_CHANGED);
    assert(field.draft[122] == 'Z' && field.draft[123] == 0);
    assert(ui_edit_key(field.draft, 122, 'X') == -KOS_EINVAL);
    assert(ui_edit_key(field.draft, 255, 'X') == -KOS_EINVAL);
    assert(ui_edit_key(0, 123, 'X') == -KOS_EINVAL);
    assert(field.canary == 0x5a);
}

int main(void) {
    struct mouse mouse={0};
    decoder();
    assert(ui_key_wait(0) == 0 && !sample);
    assert(ui_wait(&mouse,&e)==1 && sample==1);
    assert(e.wheel==-3 && e.pressed==3 && e.released==2 && e.buttons==1);
    assert(!mouse.wheel && !mouse.pressed && e.moved && e.present);
    input_errors();
    assert(!ui_bar(&m,bar,2));
    context_arrows();
    assert(send(0,15,4,0,0,0)==0 && !m.open);
    assert(key('m')==used && m.row==0);
    assert(key(KEY_DOWN)==used && m.row==3);
    assert(key(KEY_UP)==used && m.row==0);
    assert(click(15,40)==13 && !m.open);
    assert(key('m')==used && key(KEY_RIGHT)==used && m.open==bar+1);
    assert(key(KEY_DOWN)==used && key('\r')==used && m.open==bar+1);
    assert(key(KEY_LEFT)==used && key('\r')==11 && !m.open);
    assert(click(15,4)==used && click(15,24)==used && !m.open);
    assert(click(15,4)==used && click(15,30)==used && !m.open);
    assert(send(0,15,4,1,1,0)==used && send(0,45,3,1,0,0)==used && m.open==bar+1);
    assert(send(0,15,4,1,0,0)==used && send(0,15,15,0,0,1)==11);
    assert(click(15,4)==used && send(0,15,15,1,1,0)==used);
    assert(event(0,15,15,0,0,1,0)==used && !m.open);
    assert(send(0,15,15,1,1,0)==used && send(0,15,15,0,0,1)==used);
    assert(click(15,4)==used && send(0,15,15,1,1,0)==used);
    assert(send(0,15,15,0,0,1)==11);
    assert(click(15,4)==used && send(0,15,15,1,1,0)==used);
    assert(send('\r',15,40,0,0,1)==11 && !m.open);
    assert(send(0,15,4,1,1,0)==used && send(KEY_ESC,15,15,0,0,1)==used && !m.open);
    assert(send(0,15,4,1,1,0)==used && send(0,15,15,3,2,0)==used && !m.open);
    assert(send(0,15,4,0,0,3)==used && !m.open);
    assert(send(0,511,211,3,3,0)==used && m.context==bar && m.x==448 && m.y==175);
    assert(send(0,455,178,0,0,3)==used && m.open);
    assert(click(455,178)==11);
    assert(send(0,15,4,0,2,2)==used && m.context==bar);
    assert(send(0,200,100,1,1,0)==used && !m.open);
    assert(send(0,15,4,0,0,1)==used && !m.open);
    assert(key('m')==used && send('\r',15,15,1,1,0)==11);
    assert(!modal(0,0,0,1,8) && !m.lit);
    assert(!modal(0,1,1,1,8) && m.lit);
    assert(!modal(0,0,0,0,8) && !m.lit);
    assert(!modal(0,1,1,1,8) && !modal(0,0,0,1,8));
    assert(!modal(0,1,1,1,8) && m.lit);
    assert(!modal(0,1,0,1,50) && !m.lit);
    assert(!modal(0,1,0,1,8) && m.lit);
    assert(modal(0,0,0,1,8)==1 && !m.lit);
    assert(!modal(0,1,1,1,8) && !modal(0,3,2,1,8) && !m.lit);
    assert(!modal(0,0,0,1,8));
    assert(modal(KEY_ESC,1,1,1,8)==1 && send(0,15,4,0,0,1)==used && !m.open);
    assert(modal('\r',0,0,0,8)==1 && modal(0,0,1,1,8)==1);
    editor();
    return 0;
}
