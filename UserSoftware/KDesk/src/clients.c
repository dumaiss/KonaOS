/** Commands of connected programs and events for them. */
#include "desk.h"
#include "kos/console.h"

/** Events in the order of the user's actions. They wait here while a program
 * does not read. */
#define NOTES 16u
struct note {
    uint8_t window,op,id,reason;
    uint16_t a,b;
};
static struct note notes[KV_CLIENTS][NOTES];
static uint8_t noted[KV_CLIENTS];
uint8_t keyed[KV_CLIENTS];
static uint16_t lost[KV_CLIENTS]; /* window whose input was dropped, or zero */

static uint8_t find(uint8_t n, uint16_t id)
{
    uint8_t i;
    for (i=0; i<WINDOWS; ++i)
        if (window[i].owner==n+1 && window[i].id==id) return i;
    return NONE;
}

static void discard(uint8_t n, uint8_t first, uint8_t count)
{
    noted[n]-=count;
    memmove(notes[n]+first,notes[n]+first+count,(noted[n]-first)*sizeof(struct note));
}

void client_forget(uint8_t i)
{
    uint8_t n=window[i].owner-1,k;
    for (k=noted[n]; k--; )
        if (notes[n][k].window==i) {
            if (notes[n][k].op==KV_KEY) --keyed[n];
            discard(n,k,1);
        }
}

/** A new selection or place replaces the last note if that was of the same
 * widget. */
uint8_t client_note(uint8_t i, uint8_t op, uint8_t id, uint8_t reason, uint16_t a, uint16_t b)
{
    uint8_t n=window[i].owner-1;
    struct note *t=notes[n]+noted[n];
    work|=WORK_EVENTS;
    echo_room=echo_hold=0;
    if ((reason==KV_CHANGED || reason==KV_DRAG) && noted[n] && t[-1].reason==reason && t[-1].id==id &&
        t[-1].window==i && t[-1].op==op) --t;
    else if (noted[n]==NOTES) {
        if (!lost[n]) lost[n]=window[i].id;
        return 0;
    } else ++noted[n];
    if (op==KV_KEY) ++keyed[n];
    t->window=i;
    t->op=op;
    t->id=id;
    t->reason=reason;
    t->a=a;
    t->b=b;
    return 1;
}

static void destroy(uint8_t i)
{
    input_drop(i);
    client_forget(i);
    page_free(i);
    window[i].owner=0;
    if (!desk.slot[i].open) return;
    if (desk.front==i) scene_back(1);
    else {
        /* Take it out of the order below, without a change of the focus. */
        window_front(i);
        window_back(1);
        scene_damage(&desk.slot[i].bounds);
    }
}

void link_closed(uint8_t n)
{
    uint8_t i;
    for (i=0; i<WINDOWS; ++i)
        if (window[i].owner==n+1) destroy(i);
    noted[n]=0;
    keyed[n]=0;
    lost[n]=0;
}

static uint16_t limit(int v)
{
    return v<0 ? 0 : v;
}

/** Validate everything, then claim a hidden window. The program knows the
 * position it asked for, so a corrected one becomes a MOVED event. */
static uint8_t make(uint8_t n, const uint16_t *w)
{
    uint8_t i,room=NONE,own=0,all=0,reserved=(w[5] & KV_DIALOG)!=0;
    uint16_t x=w[1],y=w[2];
    struct frame *s;
    if (w[5]>15 || ((w[5] & KV_DIALOG) && (w[5] & 3)) || (w[3]&1) || w[3]<KV_MIN_WIDTH || w[3]>UI_WIDTH ||
        w[4]<KV_MIN_HEIGHT || w[4]>UI_HEIGHT-UI_BAR_HEIGHT) return KV_BAD;
    if (find(n,w[0])!=NONE) return KV_DUPLICATE;
    for (i=0; i<WINDOWS; ++i)
        if (!window[i].owner) room=i;
        else {
            if (window[i].reserved) {
                if (window[i].owner==n+1) reserved=0;
                continue;
            }
            ++all;
            if (window[i].owner==n+1) ++own;
        }
    if (room==NONE || (!reserved && (own>=KV_WINDOWS_EACH || all>=KV_WINDOWS_ALL)))
        return KV_NO_ROOM;
    if (x==KV_CENTRED && y==KV_CENTRED) {
        /* Over the program's front window, or in the middle. */
        const struct ui_rect *r=&desktop;
        for (i=0; i<desk.count; ++i)
            if (window[desk.order[i]].owner==n+1) r=&desk.slot[desk.order[i]].bounds;
        x=limit((r->left+r->right-(int)w[3])/2);
        y=limit((r->top+r->bottom-(int)w[4])/2);
    }
    memset(window+room,0,sizeof *window);
    window[room].id=w[0];
    window[room].owner=n+1;
    window[room].x=w[1];
    window[room].y=w[2];
    window[room].page=-1;
    window[room].focus=NONE;
    window[room].flags=w[5];
    window[room].reserved=reserved;
    if (x>UI_WIDTH-w[3]) x=UI_WIDTH-w[3];
    if (y<UI_BAR_HEIGHT) y=UI_BAR_HEIGHT;
    if (y>UI_HEIGHT-w[4]) y=UI_HEIGHT-w[4];
    x&=~1;
    s=desk.slot+room;
    memset(s,0,sizeof *s);
    s->bounds.left=x;
    s->bounds.top=y;
    s->bounds.right=x+w[3];
    s->bounds.bottom=y+w[4];
    s->saved=s->bounds;
    if (w[5] & KV_MAXIMIZED) {
        s->full=1;
        s->bounds=desktop;
    }
    return KV_OK;
}

/** Copy part of the client's slot to block, once, so that the program can no
 * longer change what is checked. */
static uint8_t fetch(uint8_t n, uint16_t at, uint16_t length)
{
    if (at<KV_TEXT || at>KV_SLOT_BYTES || length>KV_SLOT_BYTES-at) return 0;
    if (!length) return 1;
    memcpy(block,link_map()+KV_SLOT(n)+at,length);
    link_unmap();
    return 1;
}

static uint8_t name(uint8_t n, uint8_t i, uint16_t at)
{
    uint8_t length=0;
    if (at) {
        if (!fetch(n,at,1)) return KV_BAD;
        length=block[0];
        if (length>KV_TITLE_MAX || !fetch(n,at+1,length)) return KV_BAD;
        memcpy(window[i].title,block,length);
    }
    window[i].title[length]=0;
    scene_title(i);
    return KV_OK;
}

static uint8_t set_widgets(uint8_t n, uint8_t i, const struct kv_packet *p)
{
    uint16_t length=p->data.w[2];
    uint8_t count=p->data.b[6],status;
    if (p->data.b[7] || !fetch(n,p->data.w[1],length)) return KV_BAD;
    status=check_widgets(i,length,count);
    if (status) return status;
    input_drop(i);
    client_forget(i);
    status=widgets_set(i,length,count);
    if (!status && desk.slot[i].open) {
        struct ui_rect r;
        window_inside(i,0,&r);
        scene_damage(&r);
    }
    return status;
}

/** Copy a text into the slot, without a zero. */
static uint8_t give(uint8_t n, const char *from, uint16_t length, const struct kv_packet *p)
{
    uint16_t at=p->data.w[2],room=p->data.w[3];
    if (p->data.b[3] || at<KV_TEXT || at>KV_SLOT_BYTES || room>KV_SLOT_BYTES-at) return KV_BAD;
    result_value=length;
    if (length>room) return KV_NO_ROOM;
    if (length) {
        memcpy(link_map()+KV_SLOT(n)+at,from,length);
        link_unmap();
    }
    return KV_OK;
}

static uint8_t field(uint8_t n, uint8_t i, const struct kv_packet *p)
{
    uint16_t length;
    uint8_t status=check_field(i,p->data.b[2],&length);
    return status ? status : give(n,(const char *)block,length,p);
}

static uint8_t is_browser(uint8_t n)
{
    return client[n].id.slot==browser.slot &&
           client[n].id.generation==browser.generation;
}

/** The folder of an OPEN event, once. */
static uint8_t opened(uint8_t n, const struct kv_packet *p)
{
    uint8_t status;
    if (p->data.b[2] || !folder[0] || !is_browser(n)) return KV_UNKNOWN;
    status=give(n,folder,strlen(folder),p);
    if (!status) folder[0]=0;
    return status;
}

/** Operations and their lengths. An operation that is not in the list may
 * come from a newer library. */
static uint8_t perform(uint8_t n, const struct kv_packet *p)
{
    static const uint8_t known[][2]={
        {KV_CREATE_WINDOW,12},{KV_SET_TITLE,4},{KV_SHOW,2},{KV_CLOSE,2},
        {KV_SET_WIDGETS,8},{KV_UPDATE,11},{KV_SET_TEXT,8},{KV_ROWS_COMMAND,10},
        {KV_GET_TEXT,8},{KV_CURSOR,8},{KV_SET_MENU,6},{KV_SET_ITEM,5},{KV_START,4},
        {KV_EDIT_LINE,11},{KV_BUSY,3}
    };
    uint8_t i;
    for (i=0; known[i][0]!=p->op; )
        if (++i==sizeof known/2) return KV_UNSUPPORTED;
    if (p->length!=known[i][1]) return KV_BAD;
    if (p->op==KV_START) {
        if (!fetch(n,p->data.w[0],p->data.w[1])) return KV_BAD;
        return launch_request(p->data.w[1]);
    }
    if (p->op==KV_GET_TEXT && !p->data.w[0]) return opened(n,p);
    if (!p->data.w[0]) return KV_BAD;
    if (p->op==KV_CREATE_WINDOW) return make(n,p->data.w);
    i=find(n,p->data.w[0]);
    if (i==NONE) return KV_UNKNOWN;
    switch (p->op) {
    case KV_SET_TITLE: return name(n,i,p->data.w[1]);
    case KV_SHOW:
        input_drop(desk.front);
        scene_raise(i);
        launch_shown(n);
        return KV_OK;
    case KV_CLOSE: destroy(i); return KV_OK;
    case KV_BUSY: launch_busy(p->data.b[2]); return KV_OK;
    case KV_SET_WIDGETS: return set_widgets(n,i,p);
    case KV_UPDATE: return check_update(i,p);
    case KV_CURSOR:
        echo_stop();
        return check_cursor(i,p);
    case KV_EDIT_LINE:
        if (!fetch(n,KV_TEXT,p->data.w[4])) return KV_BAD;
        return check_line(i,p);
    case KV_SET_MENU:
        if (!fetch(n,p->data.w[1],p->data.w[2])) return KV_BAD;
        return check_menus(i,p->data.w[2]);
    case KV_SET_ITEM: return check_item(i,p->data.w[1],p->data.b[4]);
    case KV_GET_TEXT: return field(n,i,p);
    case KV_SET_TEXT:
        if (p->data.b[3] || !fetch(n,p->data.w[2],p->data.w[3])) return KV_BAD;
        return check_text(i,p->data.b[2],p->data.w[3]);
    }
    if (!fetch(n,p->data.w[3],p->data.w[4])) return KV_BAD;
    return check_rows(i,p->data.b[2],p->data.b[3],p->data.w[2],p->data.w[4]);
}

/** Answer up to LINK_BATCH commands. Return one if more are waiting. Leave a
 * command untouched while its reply has no room. */
static uint8_t serve(uint8_t n)
{
    struct kv_packet p;
    uint8_t i,status;
    for (i=0; client[n].used && link_peek(n,&p); ++i) {
        if (i==LINK_BATCH) return 1;
        if (!link_room(n,LINK_REPLY)) break;
        if (p.op==KV_PING && p.length<=KV_DATA_BYTES) p.op=KV_PONG;
        else {
            result_value=0;
            status=perform(n,&p);
            memset(p.data.b+4,0,KV_DATA_BYTES-4);
            p.data.b[2]=p.op;
            p.data.b[3]=status;
            p.data.w[2]=result_value;
            p.op=KV_RESULT;
            p.length=6;
        }
        link_send(n,&p);
        link_take(n);
    }
    return 0;
}

static struct kv_packet out;

/** Send out to the owner of this window if its ring has room. */
static uint8_t event(const struct program_window *w, uint8_t op, uint8_t length)
{
    uint8_t n=w->owner-1;
    if (!link_room(n,LINK_EVENT)) return 0;
    out.op=op;
    out.length=length;
    out.request=0;
    out.data.w[0]=w->id;
    link_send(n,&out);
    memset(&out,0,sizeof out);
    return 1;
}

/** The place is that of the normal size. */
static void tell_place(struct program_window *w, const struct frame *s)
{
    struct ui_rect r;
    if (w->x!=s->saved.left || w->y!=s->saved.top) {
        out.data.w[1]=s->saved.left;
        out.data.w[2]=s->saved.top;
        if (event(w,KV_MOVED,6)) {
            w->x=s->saved.left;
            w->y=s->saved.top;
        }
        memset(&out,0,sizeof out);
    }
    if (w->tell_size) {
        window_inside(w-window,0,&r);
        out.data.w[1]=r.right-r.left;
        out.data.w[2]=r.bottom-r.top;
        out.data.b[6]=w->minimized ? KV_MINIMIZED : s->full;
        if (event(w,KV_SIZE,7)) w->tell_size=0;
        memset(&out,0,sizeof out);
    }
}

/** Tell programs where their windows are and which one is in front. A lost
 * front comes before a new one. */
static void tell(void)
{
    uint8_t pass,i,active;
    struct program_window *w;
    for (pass=0; pass<2; ++pass)
        for (i=0,w=window; i<WINDOWS; ++i,++w) {
            if (!w->owner) continue;
            active=desk.count && desk.front==i;
            if (!pass) {
                if (w->active && !active && event(w,KV_FOCUS,3)) w->active=0;
                continue;
            }
            tell_place(w,desk.slot+i);
            if (active && !w->active) {
                out.data.b[2]=1;
                if (event(w,KV_FOCUS,3)) w->active=1;
                memset(&out,0,sizeof out);
            }
        }
}

/** Keys for the same place travel together, four in a packet. A selection or
 * place waits until the program has read the one before, so that only the
 * latest one reaches a slow program. One request for rows may be there. */
static void deliver(uint8_t n)
{
    struct note *t=notes[n];
    uint8_t used;
    if (echo_hold && noted[n]<ECHO_MOST) return;
    while (noted[n]) {
        if ((t->reason==KV_CHANGED || t->reason==KV_DRAG) && !link_room(n,2)) return;
        out.data.b[2]=t->id;
        used=1;
        if (t->op==KV_KEY) {
            out.data.w[2]=t->a;
            while (used<4 && used<noted[n] && t[used].op==KV_KEY && t[used].id==t->id &&
                   t[used].window==t->window) {
                out.data.w[2+used]=t[used].a;
                ++used;
            }
            out.data.b[3]=used;
            used=event(window+t->window,KV_KEY,4+2*used) ? used : 0;
        } else if (t->op==KV_MENU) {
            out.data.w[1]=t->a;
            used=event(window+t->window,KV_MENU,4);
        } else {
            out.data.b[3]=t->reason;
            out.data.w[2]=t->a;
            out.data.w[3]=t->b;
            used=event(window+t->window,KV_WIDGET,8);
        }
        memset(&out,0,sizeof out);
        if (!used) return;
        discard(n,0,used);
    }
    if (folder_due && is_browser(n) && link_room(n,LINK_EVENT)) {
        out.op=KV_OPEN;
        out.length=2;
        out.data.w[0]=strlen(folder);
        if (folder_due>1) {
            out.data.b[2]=KV_OPEN_START;
            out.data.b[3]=folder_due-2;
            out.length=4;
        }
        link_send(n,&out);
        memset(&out,0,sizeof out);
        folder_due=0;
    }
    if (lost[n] && link_room(n,LINK_EVENT)) {
        out.op=KV_INPUT_LOST;
        out.length=2;
        out.data.w[0]=lost[n];
        link_send(n,&out);
        memset(&out,0,sizeof out);
        lost[n]=0;
    }
}

/** Rows come before the other events, because the user sees their gap. */
static void ask(void)
{
    uint8_t i,id=0,rows;
    uint16_t first=0;
    struct program_window *w;
    for (i=0,w=window; i<WINDOWS; ++i,++w) {
        if (!w->owner) continue;
        while (w->want_rows) {
            if (!w->records) rows=0;
            else rows=list_need(i,&id,&first);
            if (!rows) {
                w->want_rows=0;
                break;
            }
            out.data.b[2]=id;
            out.data.b[3]=rows;
            out.data.w[2]=first;
            if (!event(w,KV_NEED_ROWS,6)) break;
            list_asked();
        }
        memset(&out,0,sizeof out);
    }
}

/**
 * Implementation walkthrough:
 * 1. Take the noted reasons before looking, so that new ones stay noted.
 * 2. Ended programs first, then registrations, then commands, a few of each
 *    program. All drawing happens here.
 *    Wake the client at once, it is waiting for the answer.
 * 3. Events last. A client therefore reads its RESULT before the events that
 *    the command caused. A request to close comes after everything else.
 */
void clients_turn(void)
{
    uint8_t n,why=work;
    /* Phase 1. */
    work=0;
    if (why & KOS_EV_CHILD) launch_collect();
    if (link_page<0) return;
    /* Phase 2. Registration drops ended programs itself. */
    if (why & KV_REG) link_register();
    else if (why & KOS_EV_DEATH) link_reap();
    if (why & (KV_MAIL|KV_SPACE))
        for (n=0; n<KV_CLIENTS; ++n) {
            if (serve(n)) work|=KV_MAIL;
            link_finish(n);
        }
    /* Phase 3. */
    tell();
    ask();
    for (n=0; n<KV_CLIENTS; ++n)
        if (client[n].used) deliver(n);
    for (n=0; n<WINDOWS; ++n)
        if (window[n].owner && window[n].close && event(window+n,KV_CLOSE_REQUEST,2)) window[n].close=0;
    for (n=0; n<KV_CLIENTS; ++n) link_finish(n);
}
