/** Looks and use of fields. */
#include "widgets.h"
#include "kos/keyboard.h"
#include "kos/clip.h"

/* --- INPUT ------------------------------------------------------------------ */

/** pos is the caret, state the first visible character. With KV_SELECTED the
 * next letter replaces everything, with PARTLY as well only the part between
 * anchor and the caret. Only the last field used has such a part. */
static uint8_t anchor,part_window,part_record;

/** The selection of the chosen field, whose text has n characters. */
static uint8_t selection(uint8_t n, uint8_t *from, uint8_t *to)
{
    uint8_t a=0,b=n;
    if (!(what->state & KV_SELECTED)) return 0;
    if (what->state & PARTLY) {
        if (part_window!=window_of || part_record!=which) return 0;
        a=anchor;
        b=what->pos;
        if (a>b) {
            a=b;
            b=anchor;
        }
        if (b>n) b=n;
    }
    *from=a;
    *to=b;
    return a<b;
}

static uint8_t visible(void)
{
    int w=here.r.right-here.r.left-8;
    return w<6 ? 1 : (uint16_t)w/6;
}

/** Keep the caret visible. */
static void reveal(struct kv_widget *w)
{
    uint8_t first=w->state,n=visible();
    if (w->pos<first) first=w->pos;
    if (w->pos>first+n) first=w->pos-n;
    w->state=(w->state & 0xff00) | first;
}

static void draw_input(void)
{
    char *s=(char *)(records+window[window_of].records)+what->text;
    int x=here.r.left,y=here.r.top,w=here.r.right-x,h=here.r.bottom-y;
    uint8_t first=what->state,n=strlen(s),room=visible(),caret;
    uint8_t fg=what->flags & KV_ENABLED ? UI_BLACK : UI_DARK,from,to,all=n;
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
    if (selection(all,&from,&to)) {
        from=from>first ? from-first : 0;
        to=to>first ? to-first : 0;
        if (to>n) to=n;
        if (from<to) invert(x+4+6*from,y+2,6*(to-from),8);
        return;
    }
    caret=what->pos-first;
    fill(x+4+6*caret-(caret ? 2 : 0),y+2,2,8,UI_BLACK);
}

/** The length comes last, so nobody reads an unfinished text. */
static void clip_put(const char *s, uint8_t n)
{
    uint16_t length=0;
    if (clip_page<0) return;
    (void)xwrite(clip_page,4,&length,2);
    (void)xwrite(clip_page,CLIP_TEXT,s,n);
    length=n;
    (void)xwrite(clip_page,4,&length,2);
}

/** Bring the first line of the clipboard to block. Return its length. */
static uint8_t clip_get(void)
{
    uint8_t n=0;
    if (clip_page<0 || xread(clip_page,0,block,CLIP_TEXT+255)<0 || block[5]>=32) return 0;
    if (block[5] || block[4]==255) block[CLIP_TEXT+254]=0;
    else block[CLIP_TEXT+block[4]]=0;
    while (block[CLIP_TEXT+n]>=32) ++n;
    return n;
}

/** Return one if the field has used the key. */
static uint8_t input_field(int key, uint8_t *changed)
{
    struct kv_widget *w=(struct kv_widget *)what;
    char *s=(char *)(records+window[window_of].records)+w->text;
    uint8_t n=strlen(s),pos=w->pos,from,to,chosen=selection(n,&from,&to),more=0;
    if (key==CTRL_A) {
        w->pos=n;
        w->state=(uint8_t)w->state|KV_SELECTED;
        goto drawn;
    }
    if (key==CTRL_C || key==CTRL_X) {
        if (!chosen) return 1;
        clip_put(s+from,to-from);
        if (key==CTRL_C) return 1;
        key=KEY_DELETE;
    }
    if (key==CTRL_V) {
        more=clip_get();
        if (!more) return 1;
    }
    if ((key>=32 && key<256) || key==8 || key==KEY_DELETE || more) {
        if (chosen) {
            memmove(s+from,s+to,n-to+1);
            n-=to-from;
            pos=from;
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
        } else if (more) {
            if (w->count-n<more) more=w->count-n;
            memmove(s+pos+more,s+pos,n-pos+1);
            memcpy(s+pos,block+CLIP_TEXT,more);
            pos+=more;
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
drawn:
    reveal(w);
    show(PART_WIDGET);
    return 1;
}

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

void more_press(uint8_t i, uint8_t n, int x, int y, uint8_t drag)
{
    struct kv_widget *w;
    uint8_t at,most,was;
    (void)y;
    if (page_map(i)) return;
    aim(i,n);
    w=(struct kv_widget *)what;
    if (w->kind==KV_INPUT) {
        most=strlen((char *)(records+window[i].records)+w->text);
        x-=here.r.left+4-3;
        at=(uint8_t)w->state;
        was=w->pos;
        /* Left of the field it scrolls by one character. */
        x=x<0 ? (drag && at ? at-1 : at) : at+(uint16_t)x/6;
        w->pos=x<most ? x : most;
        if (drag) {
            if (w->pos==was) goto same;
            w->state=at|KV_SELECTED|PARTLY;
        } else {
            w->state=at;
            anchor=w->pos;
            part_window=i;
            part_record=n;
        }
        reveal(w);
        show(PART_WIDGET);
    }
same:
    page_unmap();
}
