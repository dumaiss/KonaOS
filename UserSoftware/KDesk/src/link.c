/** Registration, rings and wakeups of the desktop.
 *
 * The page is mapped for a few instructions at a time: opening and closing
 * cost 0.23 ms together, one small copy by the kernel 0.66 ms. Each client
 * is woken once for all packets of a round. */
#include "link.h"

struct link_client client[KV_CLIENTS];
int link_page;
static struct kview view;

/** Addresses while the page is mapped. Volatile keeps the order of writes. */
#define AT(type,offset) ((volatile type *)((uint8_t *)view.ptr+(offset)))
#define ROW(slot) AT(struct kv_row,KV_ROWS+(slot)*sizeof(struct kv_row))
#define COMMANDS(n) AT(struct kv_ring,KV_SLOT(n)+KV_COMMANDS)
#define EVENTS(n) AT(struct kv_ring,KV_SLOT(n)+KV_EVENTS)
#define PLACE(ring,i) ((struct kv_packet *)((uint8_t *)(ring)+16u+((i)<<4)))

uint8_t *link_map(void)
{
    (void)vopen(&view);
    return view.ptr;
}

void link_unmap(void)
{
    (void)vclose(&view);
}

/** The page is cleared and complete before its name exists. */
int link_open(uint8_t zone, uint16_t width, uint16_t height)
{
    struct kos_pid self;
    struct kv_header *h;
    int rc=xalloc(KV_PAGE_BYTES,0);
    link_page=-1;
    if (rc<0) return rc;
    link_page=rc;
    rc=xview(link_page,0,KV_PAGE_BYTES,zone,&view);
    if (!rc) {
        rc=kos_self(&self);
        if (!rc) rc=vopen(&view);
        if (!rc) {
            memset(view.ptr,0,KV_PAGE_BYTES);
            h=view.ptr;
            memcpy(h->signature,"KV01",4);
            h->major=KV_MAJOR;
            h->minor=KV_MINOR;
            h->desktop=self;
            h->slots=KV_CLIENTS;
            h->width=width;
            h->height=height;
            link_unmap();
            rc=xpublish(KV_NAME,link_page);
        }
        if (rc) (void)vfree(&view);
    }
    if (rc) {
        (void)xfree(link_page);
        link_page=-1;
    }
    return rc;
}

void link_away(uint8_t away)
{
    if (link_page<0) return;
    ((volatile struct kv_header *)link_map())->away=away;
    link_unmap();
}

/** Remove the client's state first, then let the slot go. */
static void release(uint8_t n)
{
    link_closed(n);
    client[n].used=0;
}

void link_reap(void)
{
    uint8_t n;
    for (n=0; n<KV_CLIENTS; ++n)
        if (client[n].used && kos_alive(&client[n].id)!=1) release(n);
}

/** Clear the number, write the rest, store the number last. */
static void answer(const struct kos_pid *id, uint8_t result, uint8_t number)
{
    volatile struct kv_row *row;
    (void)link_map();
    row=ROW(id->slot);
    row->answered=0;
    row->answered_generation=id->generation;
    row->result=result;
    row->answered=number;
    link_unmap();
}

/** Return the slot of this exact process, or KV_CLIENTS. */
static uint8_t owner(const struct kos_pid *id)
{
    uint8_t n;
    for (n=0; n<KV_CLIENTS; ++n)
        if (client[n].used && client[n].id.slot==id->slot &&
            client[n].id.generation==id->generation) break;
    return n;
}

/** Give the first free slot to a new client. Texts and packets of an
 * earlier one may stay, the two ring headers may not. */
static uint8_t admit(const struct kos_pid *id)
{
    uint8_t n;
    for (n=0; n<KV_CLIENTS && client[n].used; ++n) ;
    if (n==KV_CLIENTS) return KV_FULL;
    (void)link_map();
    memset((void *)COMMANDS(n),0,sizeof(struct kv_ring));
    memset((void *)EVENTS(n),0,sizeof(struct kv_ring));
    link_unmap();
    memset(client+n,0,sizeof *client);
    client[n].id=*id;
    client[n].used=1;
    return n;
}

/**
 * Implementation walkthrough:
 * 1. Drop dead clients first, so that their slots can be given again.
 * 2. Copy one row at a time. Handle a request only if its process lives and
 *    the row still holds the same request afterwards. A row that is just
 *    being written will send KV_REG again.
 * 3. A repeated CONNECT keeps its slot and its rings. If the client has
 *    ended before the answer, take the slot back at once.
 */
void link_register(void)
{
    uint8_t slot,n,result,same;
    struct kv_row r;
    struct kos_pid id;
    /* Phase 1. */
    link_reap();
    for (slot=0; slot<KOS_PROCESS_SLOTS; ++slot) {
        /* Phase 2. Pass over rows without a request while mapped. */
        (void)link_map();
        for (; slot<KOS_PROCESS_SLOTS; ++slot) {
            memcpy(&r,(const void *)ROW(slot),sizeof r);
            if (r.request && (r.request!=r.answered ||
                              r.generation!=r.answered_generation)) break;
        }
        link_unmap();
        if (slot==KOS_PROCESS_SLOTS) break;
        id.slot=slot;
        id.generation=r.generation;
        if (kos_alive(&id)!=1) continue;
        (void)link_map();
        same=!memcmp((const void *)ROW(slot),&r,sizeof r);
        link_unmap();
        if (!same) continue;
        /* Phase 3. */
        n=owner(&id);
        if (r.operation==KV_CONNECT) result=n<KV_CLIENTS ? n : admit(&id);
        else if (r.operation==KV_DISCONNECT) {
            if (n<KV_CLIENTS) release(n);
            result=KV_CLOSED;
        } else result=KV_INVALID;
        answer(&id,result,r.request);
        if (kos_notify(&id,KV_REG)<0 && result<KV_CLIENTS) release(result);
    }
}

/** Take the slot back from a client whose counts make no sense. It learns
 * this from its row, whose answer no longer names a slot. */
static void refuse(uint8_t n)
{
    struct kos_pid id=client[n].id;
    uint8_t number;
    (void)link_map();
    number=ROW(id.slot)->answered;
    link_unmap();
    release(n);
    answer(&id,KV_INVALID,number);
    (void)kos_notify(&id,KV_REG);
}

uint8_t link_peek(uint8_t n, struct kv_packet *packet)
{
    struct link_client *c=client+n;
    volatile struct kv_ring *ring;
    uint8_t waiting;
    (void)link_map();
    ring=COMMANDS(n);
    waiting=ring->write_count-c->taken;
    if (waiting && waiting<=KV_COMMAND_PLACES)
        memcpy(packet,PLACE(ring,c->taken&(KV_COMMAND_PLACES-1u)),sizeof *packet);
    link_unmap();
    if (waiting<=KV_COMMAND_PLACES) return waiting!=0;
    refuse(n);
    return 0;
}

void link_take(uint8_t n)
{
    ++client[n].taken;
    client[n].bits|=KV_SPACE;
}

/** The second look closes the gap between a count read before the flag was
 * set and a client that has just emptied its ring. A read count that makes
 * no sense looks full, so nothing is overwritten. */
uint8_t link_room(uint8_t n, uint8_t limit)
{
    struct link_client *c=client+n;
    volatile struct kv_ring *ring;
    uint8_t room=1;
    (void)link_map();
    ring=EVENTS(n);
    if ((uint8_t)(c->sent-ring->read_count)>=limit) {
        ring->want_space=c->want=1;
        if ((uint8_t)(c->sent-ring->read_count)>=limit) room=0;
    }
    if (room && c->want) ring->want_space=c->want=0;
    link_unmap();
    return room;
}

void link_send(uint8_t n, const struct kv_packet *packet)
{
    struct link_client *c=client+n;
    volatile struct kv_ring *ring;
    (void)link_map();
    ring=EVENTS(n);
    memcpy(PLACE(ring,c->sent&(KV_EVENT_PLACES-1u)),packet,sizeof *packet);
    ring->write_count=++c->sent;
    link_unmap();
    c->bits|=KV_MAIL;
}

/** Order matters: first the read count, then the flag. */
void link_finish(uint8_t n)
{
    struct link_client *c=client+n;
    if (!c->used || !c->bits) return;
    if (c->bits & KV_SPACE) {
        volatile struct kv_ring *ring;
        (void)link_map();
        ring=COMMANDS(n);
        ring->read_count=c->taken;
        if (!ring->want_space) c->bits&=~KV_SPACE;
        link_unmap();
    }
    if (c->bits) (void)kos_notify(&c->id,c->bits);
    c->bits=0;
}
