/** The window commands of connected programs, and programs started beside
 * the desktop. Only this file changes window[]. */
#include "kos.h"
#include "kos/app.h"
#include "clients.h"

struct program_window window[PROGRAMS];
/** Programs that KView started and must collect. Slot zero is never one. */
struct kos_pid started[KV_WINDOWS_ALL];
static int failed;

static void damage(const struct ui_rect *r)
{
    if (!failed) failed=scene_damage(r);
}

/** Redraw the front window after a change of depth. A folder needs its
 * scroll track again, which only the front one owns. */
static void front(void)
{
    if (!desk.count) return;
    if (IS_FOLDER(desk.front)) align_view(desk.front);
    damage(&desk.slot[desk.front].bounds);
}

static uint8_t find(uint8_t n, uint16_t id)
{
    uint8_t i;
    for (i=0; i<PROGRAMS; ++i)
        if (window[i].owner==n+1 && window[i].id==id) return i;
    return NONE;
}

/** The order below the window survives. No event for the removed one. */
static void destroy(uint8_t i)
{
    uint8_t id=FOLDERS+i,old=desk.front;
    window[i].owner=0;
    scene_title(id);
    if (!desk.slot[id].open) return;
    ui_window_focus(&desk,id);
    ui_window_back(&desk,1);
    damage(&desk.slot[id].bounds);
    if (old==id) front();
}

void link_closed(uint8_t n)
{
    uint8_t i;
    for (i=0; i<PROGRAMS; ++i)
        if (window[i].owner==n+1) destroy(i);
}

/** Validate everything, then claim a hidden window. The program knows the
 * position it asked for, so a corrected one becomes a MOVED event. */
static uint8_t make(uint8_t n, const uint16_t *w)
{
    uint8_t i,room=NONE,own=0;
    uint16_t x=w[1],y=w[2];
    struct ui_window *s;
    if (w[5] || (w[3]&1) || w[3]<KV_MIN_WIDTH || w[3]>UI_WIDTH ||
        w[4]<KV_MIN_HEIGHT || w[4]>UI_HEIGHT-UI_BAR_HEIGHT) return KV_BAD;
    if (find(n,w[0])!=NONE) return KV_DUPLICATE;
    for (i=0; i<PROGRAMS; ++i)
        if (!window[i].owner) room=i;
        else if (window[i].owner==n+1) ++own;
    if (own>=KV_WINDOWS_EACH || room==NONE) return KV_NO_ROOM;
    memset(window+room,0,sizeof *window);
    window[room].id=w[0];
    window[room].owner=n+1;
    window[room].x=x;
    window[room].y=y;
    if (x>UI_WIDTH-w[3]) x=UI_WIDTH-w[3];
    if (y<UI_BAR_HEIGHT) y=UI_BAR_HEIGHT;
    if (y>UI_HEIGHT-w[4]) y=UI_HEIGHT-w[4];
    x&=~1;
    s=&desk.slot[FOLDERS+room];
    memset(s,0,sizeof *s);
    s->bounds.left=x;
    s->bounds.top=y;
    s->bounds.right=x+w[3];
    s->bounds.bottom=y+w[4];
    return KV_OK;
}

/** Copy the text once, so that a later change cannot exceed the check. */
static uint8_t name(uint8_t n, uint8_t i, uint16_t at)
{
    uint8_t length=0;
    struct ui_rect bar;
    if (at) {
        if (at<KV_TEXT || at>=KV_SLOT_BYTES) return KV_BAD;
        (void)xread(link_page,KV_SLOT(n)+at,&length,1);
        if (length>KV_TITLE_MAX || at+1+length>KV_SLOT_BYTES) return KV_BAD;
        if (length) (void)xread(link_page,KV_SLOT(n)+at+1,window[i].title,length);
    }
    window[i].title[length]=0;
    scene_title(FOLDERS+i);
    if (desk.slot[FOLDERS+i].open) {
        bar=desk.slot[FOLDERS+i].bounds;
        bar.bottom=bar.top+12;
        damage(&bar);
    }
    return KV_OK;
}

static void show(uint8_t i)
{
    uint8_t id=FOLDERS+i,old=desk.front,any=desk.count;
    if (desk.slot[id].open) {
        if (old==id) return;
        ui_window_focus(&desk,id);
    } else ui_window_open(&desk,id,&desk.slot[id].bounds);
    damage(&desk.slot[id].bounds);
    if (any) damage(&desk.slot[old].bounds);
}

/** Return the status of one command. Unknown operations are invalid. */
static uint8_t perform(uint8_t n, const struct kv_packet *p)
{
    uint8_t i;
    if (p->length<2 || !p->data.w[0]) return KV_BAD;
    if (p->op==KV_CREATE_WINDOW) return p->length==12 ? make(n,p->data.w) : KV_BAD;
    if (p->op<KV_SET_TITLE || p->op>KV_CLOSE ||
        p->length!=(p->op==KV_SET_TITLE ? 4 : 2)) return KV_BAD;
    i=find(n,p->data.w[0]);
    if (i==NONE) return KV_UNKNOWN;
    if (p->op==KV_SET_TITLE) return name(n,i,p->data.w[1]);
    if (p->op==KV_SHOW) show(i);
    else destroy(i);
    return KV_OK;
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
            status=perform(n,&p);
            memset(p.data.b+4,0,KV_DATA_BYTES-4);
            p.data.b[2]=p.op;
            p.data.b[3]=status;
            p.op=KV_RESULT;
            p.length=4;
        }
        link_send(n,&p);
        link_take(n);
    }
    return 0;
}

/** Send one event if its client has room for it. */
static uint8_t event(const struct program_window *w, uint8_t op, uint8_t length,
                     uint16_t a, uint16_t b)
{
    struct kv_packet p;
    uint8_t n=w->owner-1;
    if (!link_room(n,LINK_EVENT)) return 0;
    memset(&p,0,sizeof p);
    p.op=op;
    p.length=length;
    p.data.w[0]=w->id;
    p.data.w[1]=a;
    p.data.w[2]=b;
    link_send(n,&p);
    return 1;
}

/** Tell programs what differs from their knowledge. Report a lost focus
 * before a new one. What finds no room stays different until KV_SPACE. */
static void tell(void)
{
    uint8_t pass,i,active;
    struct program_window *w;
    const struct ui_rect *r;
    for (pass=0; pass<2; ++pass)
        for (i=0,w=window; i<PROGRAMS; ++i,++w) {
            if (!w->owner) continue;
            active=desk.count && desk.front==FOLDERS+i;
            if (!pass) {
                if (w->active && !active && event(w,KV_FOCUS,3,0,0)) w->active=0;
                continue;
            }
            r=&desk.slot[FOLDERS+i].bounds;
            if ((w->x!=r->left || w->y!=r->top) && event(w,KV_MOVED,6,r->left,r->top)) {
                w->x=r->left;
                w->y=r->top;
            }
            if (active && !w->active && event(w,KV_FOCUS,3,1,0)) w->active=1;
            if (w->close && event(w,KV_CLOSE_REQUEST,2,0,0)) w->close=0;
        }
}

/** Take the status of ended programs, so that their records become free. */
static void collect(void)
{
    uint8_t i;
    uint16_t status;
    int rc;
    for (i=0; i<KV_WINDOWS_ALL; ++i) {
        if (!started[i].slot) continue;
        rc=kos_wait(started+i,1,&status);
        if (rc!=-KOS_EAGAIN && rc!=-KOS_EHELD) started[i].slot=0;
    }
}

/**
 * Implementation walkthrough:
 * 1. Take the noted reasons before looking, so that new ones stay noted.
 * 2. Ended programs first, then registrations, then commands, a few of each
 *    program. All drawing happens here.
 * 3. Events last. A client therefore reads its RESULT before the events that
 *    the command caused. Wake each client once for everything.
 */
int clients_turn(void)
{
    uint8_t n,why=work;
    /* Phase 1. */
    work=0;
    failed=0;
    if (why & KOS_EV_CHILD) collect();
    if (link_page<0) return 0;
    /* Phase 2. Registration drops ended programs itself. */
    if (why & KV_REG) link_register();
    else if (why & KOS_EV_DEATH) link_reap();
    if (why & (KV_MAIL|KV_SPACE))
        for (n=0; n<KV_CLIENTS; ++n)
            if (serve(n)) work|=KV_MAIL;
    /* Phase 3. */
    tell();
    for (n=0; n<KV_CLIENTS; ++n) link_finish(n);
    return failed;
}

int client_ask(uint8_t id)
{
    window[id-FOLDERS].close=1;
    work|=WORK_EVENTS;
    return 0;
}

/** The program keeps the folder as its directory. KView returns to its own.
 * It gets no console and no input, only what it opens itself. */
int client_launch(void)
{
    struct app_extent image;
    uint8_t i;
    int rc=prepare();
    if (rc) return rc;
    for (i=0; i<KV_WINDOWS_ALL && started[i].slot; ++i) ;
    if (i==KV_WINDOWS_ALL) rc=-KOS_EMFILE;
    else {
        if (job.kind==APP_TILE) {
            rc=app_resolve(job.request,&image);
            if (!rc) rc=kos_start_extent(job.request,job.args,image.base,image.length,
                                         KOS_START_BACKGROUND,0,0,started+i);
        } else rc=kos_start(job.request,job.args,KOS_START_BACKGROUND,0,0,started+i);
        if (rc) started[i].slot=0;
    }
    (void)chdir(job.cwd);
    return rc;
}

int client_start(uint8_t id)
{
    int rc;
    if (!IS_FOLDER(id) || chosen==NONE || !program(view[id].entries[chosen].reserved)) return 0;
    item_path(id,chosen,job.request);
    job.kind=view[id].entries[chosen].reserved;
    job.slot=id;
    job.index=chosen;
    job.args[0]=0;
    rc=client_launch();
    if (!rc) {
        job.request[0]=0;
        return 0;
    }
    result(rc,0,0);
    return ALERT;
}
