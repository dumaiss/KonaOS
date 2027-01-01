/** Registration, rings and wakeups of the desktop.
 *
 * KView has no 8 KB of address space to map the page, so every access is a
 * copy by the kernel. A copy of a whole ring costs less than a millisecond.
 * Each client is woken once for all packets of a round. */
#include "link.h"

struct link_client client[KV_CLIENTS];
int link_page;

#define ROW(slot,field) (KV_ROWS+(slot)*sizeof(struct kv_row)+__builtin_offsetof(struct kv_row,field))
#define RING(n,ring) (KV_SLOT(n)+(ring))

static void get(uint16_t at, void *to, uint16_t bytes)
{
    (void)xread(link_page,at,to,bytes);
}

static void put(uint16_t at, const void *from, uint16_t bytes)
{
    (void)xwrite(link_page,at,from,bytes);
}

/** The page is cleared and complete before its name exists. */
int link_open(uint16_t width, uint16_t height)
{
    static struct kv_header h;
    uint16_t at;
    int rc=xalloc(KV_PAGE_BYTES,0);
    link_page=-1;
    if (rc<0) return rc;
    link_page=rc;
    memset(file_bytes,0,sizeof file_bytes);
    for (at=0; at<KV_PAGE_BYTES; at+=sizeof file_bytes) put(at,file_bytes,sizeof file_bytes);
    h.signature[0]='K';
    h.signature[1]='V';
    h.signature[2]='0';
    h.signature[3]='1';
    h.major=KV_MAJOR;
    h.minor=KV_MINOR;
    h.slots=KV_CLIENTS;
    h.width=width;
    h.height=height;
    rc=kos_self(&h.desktop);
    if (!rc) {
        put(0,&h,sizeof h);
        rc=xpublish(KV_NAME,link_page);
    }
    if (rc<0) {
        (void)xfree(link_page);
        link_page=-1;
        return rc;
    }
    return 0;
}

void link_away(uint8_t away)
{
    if (link_page>=0) put(__builtin_offsetof(struct kv_header,away),&away,1);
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
    struct { uint32_t generation; uint8_t result, answered; } a;
    a.generation=id->generation;
    a.result=result;
    a.answered=0;
    put(ROW(id->slot,answered_generation),&a,sizeof a);
    put(ROW(id->slot,answered),&number,1);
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

/** Give the first free slot to a new client. Titles and packets of an
 * earlier one may stay, the two ring headers may not. */
static uint8_t admit(const struct kos_pid *id)
{
    struct kv_ring ring;
    uint8_t n;
    for (n=0; n<KV_CLIENTS && client[n].used; ++n) ;
    if (n==KV_CLIENTS) return KV_FULL;
    memset(&ring,0,sizeof ring);
    put(RING(n,KV_COMMANDS),&ring,sizeof ring);
    put(RING(n,KV_EVENTS),&ring,sizeof ring);
    memset(client+n,0,sizeof *client);
    client[n].id=*id;
    client[n].used=1;
    return n;
}

/**
 * Implementation walkthrough:
 * 1. Drop dead clients first, so that their slots can be given again.
 * 2. Copy all rows once. Handle a request only if its process lives and the
 *    row still holds the same request afterwards.
 * 3. A repeated CONNECT keeps its slot and its rings. If the client has
 *    ended before the answer, take the slot back at once.
 */
void link_register(void)
{
    uint8_t row,n,result;
    const struct kv_row *r=(const struct kv_row *)file_bytes;
    /* Phase 1. */
    link_reap();
    /* Phase 2. The table is not used by anything else during the scan. */
    get(KV_ROWS,file_bytes,KOS_PROCESS_SLOTS*sizeof *r);
    for (row=0; row<KOS_PROCESS_SLOTS; ++row,++r) {
        struct kos_pid id;
        struct kv_row now;
        if (!r->request ||
            (r->request==r->answered && r->generation==r->answered_generation)) continue;
        id.slot=row;
        id.generation=r->generation;
        if (kos_alive(&id)!=1) continue;
        get(KV_ROWS+row*sizeof now,&now,sizeof now);
        /* A row that is just being written will send KV_REG again. */
        if (memcmp(&now,r,sizeof now)) continue;
        /* Phase 3. */
        n=owner(&id);
        if (r->operation==KV_CONNECT) result=n<KV_CLIENTS ? n : admit(&id);
        else if (r->operation==KV_DISCONNECT) {
            if (n<KV_CLIENTS) release(n);
            result=KV_CLOSED;
        } else result=KV_INVALID;
        answer(&id,result,r->request);
        if (kos_notify(&id,KV_REG)<0 && result<KV_CLIENTS) release(result);
    }
}

/** Take the slot back from a client whose counts make no sense. It learns
 * this from its row, whose answer no longer names a slot. */
static void refuse(uint8_t n)
{
    struct kos_pid id=client[n].id;
    uint8_t number;
    get(ROW(id.slot,answered),&number,1);
    release(n);
    answer(&id,KV_INVALID,number);
    (void)kos_notify(&id,KV_REG);
}

uint8_t link_peek(uint8_t n, struct kv_packet *packet)
{
    struct link_client *c=client+n;
    uint8_t written;
    get(RING(n,KV_COMMANDS),&written,1);
    written-=c->taken;
    if (!written) return 0;
    if (written>KV_COMMAND_PLACES) {
        refuse(n);
        return 0;
    }
    get(RING(n,KV_COMMANDS)+16+((c->taken&(KV_COMMAND_PLACES-1u))<<4),packet,sizeof *packet);
    return 1;
}

void link_take(uint8_t n)
{
    ++client[n].taken;
    client[n].bits|=KV_SPACE;
}

/** Return the number of packets that the client has not read. A count that
 * makes no sense looks full, so nothing is overwritten. */
static uint8_t waiting(uint8_t n)
{
    uint8_t taken;
    get(RING(n,KV_EVENTS)+2,&taken,1);
    return client[n].sent-taken;
}

/** The second look closes the gap between a count read before the flag was
 * set and a client that has just emptied its ring. */
uint8_t link_room(uint8_t n, uint8_t limit)
{
    struct link_client *c=client+n;
    uint8_t want=1;
    if (waiting(n)>=limit) {
        put(RING(n,KV_EVENTS)+1,&want,1);
        c->want=1;
        if (waiting(n)>=limit) return 0;
    }
    if (c->want) {
        want=c->want=0;
        put(RING(n,KV_EVENTS)+1,&want,1);
    }
    return 1;
}

void link_send(uint8_t n, const struct kv_packet *packet)
{
    struct link_client *c=client+n;
    put(RING(n,KV_EVENTS)+16+((c->sent&(KV_EVENT_PLACES-1u))<<4),packet,sizeof *packet);
    ++c->sent;
    put(RING(n,KV_EVENTS),&c->sent,1);
    c->bits|=KV_MAIL;
}

/** Order matters: first the read count, then the flag. */
void link_finish(uint8_t n)
{
    struct link_client *c=client+n;
    uint8_t want;
    if (!c->used || !c->bits) return;
    if (c->bits & KV_SPACE) {
        put(RING(n,KV_COMMANDS)+2,&c->taken,1);
        get(RING(n,KV_COMMANDS)+1,&want,1);
        if (!want) c->bits&=~KV_SPACE;
    }
    if (c->bits) (void)kos_notify(&c->id,c->bits);
    c->bits=0;
}
