/** The text on the display of a terminal. KView does not know what programs
 * write, so it reads the letters from the pixels. */
#include "act.h"
#include "kos/clip.h"
#include "kos/keyboard.h"
#include "kos/screen.h"
#include "kos/xmem.h"

#define COLS 85u
#define LINE_BYTES 64u
#define ROW_BITS (8u*LINE_BYTES)
void bits_read(uint8_t line, uint8_t *to);
void bits_write(uint8_t line, const uint8_t *from);
void bits_cells(uint8_t line, uint8_t *to);
uint8_t bits_find(const uint8_t *cell, const uint8_t *pages);
/** The letters of libgfx: page k has line k of all of them. */
extern uint8_t gfx_font6_page;

static uint8_t line_of(uint8_t row)
{
    return KOS_SCREEN->origin+(uint8_t)(row<<3);
}

/* --- While a program has the whole display --------------------------------- */

static int kept; /* its memory, or zero */

void text_drop(void)
{
    if (kept) (void)xfree(kept);
    kept=0;
}

void text_save(void)
{
    uint8_t row,k,y;
    int rc=xalloc(KOS_SCREEN_ROWS*ROW_BITS,0);
    if (rc<0) return;
    kept=rc;
    (void)gfx_wait();
    for (row=0; row<KOS_SCREEN_ROWS; ++row) {
        y=line_of(row);
        for (k=0; k<8; ++k) bits_read(y++,block+(uint16_t)k*LINE_BYTES);
        if (xwrite(kept,(uint16_t)row<<9,block,ROW_BITS)!=ROW_BITS) {
            text_drop();
            return;
        }
    }
}

uint8_t text_restore(void)
{
    uint8_t row,k,y;
    if (!kept) return 0;
    (void)gfx_wait();
    for (row=0; row<KOS_SCREEN_ROWS; ++row) {
        if (xread(kept,(uint16_t)row<<9,block,ROW_BITS)!=ROW_BITS) break;
        y=line_of(row);
        for (k=0; k<8; ++k) bits_write(y++,block+(uint16_t)k*LINE_BYTES);
    }
    text_drop();
    return row==KOS_SCREEN_ROWS;
}

/* --- Copy ------------------------------------------------------------------ */

static uint8_t cell[8];

/** The character in a column of the row in block, also in reverse. */
static uint8_t letter(uint8_t col)
{
    const uint8_t *p=block+col,*pages=(const uint8_t *)((uint16_t)gfx_font6_page<<8);
    uint8_t k,some=0,all=0xfc,c;
    for (k=0; k<8; ++k,p+=COLS) {
        c=*p;
        cell[k]=c;
        some|=c;
        all&=c;
    }
    if (!some || all==0xfc) return ' ';
    c=bits_find(cell,pages);
    if (c!=' ') return c;
    for (k=0; k<8; ++k) cell[k]^=0xfc;
    return bits_find(cell,pages);
}

/** Without the blanks at the end of a row. Text that reaches the last column
 * goes on in the next row. The length comes last, so nobody reads an
 * unfinished text. */
static void text_copy(uint16_t from, uint16_t to)
{
    char *out=(char *)block+8*COLS;
    uint16_t length=0;
    uint8_t col,end,n,k,y;
    if (clip_page<0) return;
    (void)xwrite(clip_page,4,&length,2);
    while (from<to) {
        col=from%COLS;
        end=to-from<COLS-col ? col+(uint8_t)(to-from) : COLS;
        y=line_of(from/COLS);
        for (k=0; k<8; ++k) bits_cells(y++,block+k*COLS);
        from+=end-col;
        for (n=k=0; col<end; ++col)
            if ((out[k++]=letter(col))!=' ') n=k;
        if (from<to && n<k) out[n++]='\n';
        if (n) (void)xwrite(clip_page,CLIP_TEXT+length,out,n);
        length+=n;
        follow();
    }
    (void)xwrite(clip_page,4,&length,2);
}

/** Places count through all rows, between the characters. */
uint8_t selecting;
static uint16_t first,last;

static uint16_t place(void)
{
    if (e.y<KOS_SCREEN_BAR) return 0;
    return ((uint8_t)(e.y-KOS_SCREEN_BAR)>>3)*COLS+(uint16_t)(e.x+3)/6;
}

/** Exchange ink and paper between two places. */
static void mark(uint16_t a, uint16_t b)
{
    uint16_t to=b;
    uint8_t col,n;
    if (a>b) {
        to=a;
        a=b;
    }
    clip=&desktop;
    while (a<to) {
        col=a%COLS;
        n=to-a<COLS-col ? to-a : COLS-col;
        flip(col*6,KOS_SCREEN_BAR+8*(uint8_t)(a/COLS),n*6,8,KOS_SCREEN_INK^KOS_SCREEN_PAPER);
        a+=n;
    }
}

static uint16_t paste_end;

uint8_t text_select(void)
{
    uint16_t now;
    if (!selecting) {
        if (!(e.pressed & MOUSE_LEFT) || e.y<KOS_SCREEN_BAR) return 0;
        first=last=place();
        selecting=1;
        paste_end=0;
    }
    now=place();
    if (e.present && now!=last) {
        mark(last,now);
        last=now;
    }
    if (e.present && (e.buttons & MOUSE_LEFT) && !(e.pressed & MOUSE_RIGHT) && e.key!=KEY_ESC)
        return 1;
    selecting=0;
    mark(first,last);
    if (e.present && !(e.buttons & MOUSE_LEFT) && !(e.pressed & MOUSE_RIGHT) && e.key!=KEY_ESC) {
        (void)gfx_wait();
        if (first<last) text_copy(first,last);
        else if (first>last) text_copy(last,first);
    }
    return 1;
}

/* --- Paste ----------------------------------------------------------------- */

static uint16_t paste_at;
static uint8_t ready,sent; /* characters in piece */
static char piece[16];

void paste_begin(void)
{
    paste_at=paste_end=0;
    ready=sent=0;
    if (clip_page<0 || xread(clip_page,4,&paste_end,2)!=2 || paste_end>CLIP_MOST) paste_end=0;
}

/** The end of a line is the Enter key, and a tab a blank, as the prompt uses
 * that key itself. No other control character arrives. */
uint16_t paste_more(int keys)
{
    uint8_t n,i;
    char c;
    int rc;
    if (!paste_end) return KOS_FOREVER;
    if (sent==ready) {
        n=paste_end-paste_at<sizeof piece ? paste_end-paste_at : sizeof piece;
        ready=sent=0;
        if (!n || xread(clip_page,CLIP_TEXT+paste_at,piece,n)!=n) {
            paste_end=0;
            return KOS_FOREVER;
        }
        paste_at+=n;
        for (i=0; i<n; ++i) {
            c=piece[i];
            if (c=='\n') c='\r';
            else if (c=='\t') c=' ';
            else if ((uint8_t)c<32 || c==127) continue;
            piece[ready++]=c;
        }
        if (!ready) return 1;
    }
    rc=keyboard_type(keys,piece+sent,ready-sent);
    if (rc<0) paste_end=0;
    else sent+=rc;
    return rc>0 ? 1 : 3;
}
