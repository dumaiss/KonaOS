/** Looks and use of the widgets that are neither buttons nor lists. */
#include "widgets.h"
#include "kos/keyboard.h"

/* --- INPUT ------------------------------------------------------------------ */

/** pos is the caret, state the first visible character, with KV_SELECTED if
 * the next letter replaces everything. */
static uint8_t cells(void)
{
    int w=here.r.right-here.r.left-8;
    return w<6 ? 1 : (uint16_t)w/6;
}

/** Keep the caret visible. */
static void reveal(struct kv_widget *w)
{
    uint8_t first=w->state,n=cells();
    if (w->pos<first) first=w->pos;
    if (w->pos>first+n) first=w->pos-n;
    w->state=(w->state & 0xff00) | first;
}

static void draw_input(void)
{
    char *s=(char *)(records+window[window_of].records)+what->text;
    int x=here.r.left,y=here.r.top,w=here.r.right-x,h=here.r.bottom-y;
    uint8_t first=what->state,n=strlen(s),room=cells(),caret;
    uint8_t fg=what->flags & KV_ENABLED ? UI_BLACK : UI_DARK;
    int end;
    n=n>first ? n-first : 0;
    if (n>room) n=room;
    end=x+4+6*n;
    frame(x,y,w,h,1,fg);
    fill(x+2,y+1,w-4,1,UI_WHITE);
    fill(x+2,y+2,2,h-3,UI_WHITE);
    fill(end,y+2,x+w-2-end,h-3,UI_WHITE);
    fill(x+4,y+10,end-x-4,h-11,UI_WHITE);
    text(x+4,y+2,s+first,n,fg,UI_WHITE,GFX_FONT_6X8);
    if (window[window_of].focus!=which || !in_front()) return;
    if (what->state & KV_SELECTED) invert(x+4,y+2,6*n,8);
    caret=what->pos-first;
    fill(x+4+6*caret-(caret ? 2 : 0),y+2,2,8,UI_BLACK);
}

/** Return one if the field has used the key. */
static uint8_t input_field(int key, uint8_t *changed)
{
    struct kv_widget *w=(struct kv_widget *)what;
    char *s=(char *)(records+window[window_of].records)+w->text;
    uint8_t n=strlen(s),pos=w->pos;
    if ((key>=32 && key<256) || key==8 || key==KEY_DELETE) {
        if ((w->state & KV_SELECTED) && n) {
            s[0]=0;
            n=pos=0;
            *changed=1;
            if (key==8 || key==127 || key==KEY_DELETE) goto done;
        }
        if (key==8 || key==127) {
            if (!pos) goto done;
            --pos;
            key=KEY_DELETE;
        }
        if (key==KEY_DELETE) {
            if (pos==n) goto done;
            memmove(s+pos,s+pos+1,n-pos);
        } else {
            if (n>=w->count) goto done;
            memmove(s+pos+1,s+pos,n-pos+1);
            s[pos++]=key;
        }
        *changed=1;
    } else switch (key) {
    case KEY_LEFT: if (pos) --pos; break;
    case KEY_RIGHT: if (pos<n) ++pos; break;
    case KEY_HOME: pos=0; break;
    case KEY_END: pos=n; break;
    default: return 0;
    }
done:
    w->pos=pos;
    w->state&=0xff;
    reveal(w);
    show(PART_WIDGET);
    return 1;
}

/* --- All of them ------------------------------------------------------------ */

void more_look(void)
{
    if (what->kind==KV_INPUT) draw_input();
}

/** The value for the program: of a field its length. */
uint8_t more_key(uint8_t i, uint8_t n, int key)
{
    uint8_t changed=0,used=0,id;
    uint16_t value=0;
    if (page_map(i)) return 0;
    aim(i,n);
    id=what->id;
    if (what->kind==KV_INPUT) {
        used=input_field(key,&changed);
        value=strlen((char *)(records+window[i].records)+what->text);
    }
    page_unmap();
    if (changed) client_note(i,KV_WIDGET,id,KV_CHANGED,value,0);
    return used;
}

void more_press(uint8_t i, uint8_t n, int x, int y)
{
    struct kv_widget *w;
    uint8_t at,most;
    (void)y;
    if (page_map(i)) return;
    aim(i,n);
    w=(struct kv_widget *)what;
    if (w->kind==KV_INPUT) {
        most=strlen((char *)(records+window[i].records)+w->text);
        x-=here.r.left+4-3;
        if (x<0) x=0;
        at=(uint8_t)w->state;
        x=at+(uint16_t)x/6;
        w->pos=x<most ? x : most;
        w->state=at;
        reveal(w);
        show(PART_WIDGET);
    }
    page_unmap();
}
