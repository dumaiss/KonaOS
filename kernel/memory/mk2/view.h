/* KonaOS per-process zone state on the Zephyr-80 Mk2 board (kernel-private).
 *
 * Architecture 2.7.6: a program declares up to four data zones, runs of
 * consecutive logical pages 1..6 of its own mapping (formats/include/exe.h,
 * docs/exe-format.md).  The loader copies the EXE's zone bytes into the
 * program's row here; the row lives in the fixed region (system entries 1-2)
 * because the code that reads it runs with no cold set mapped.
 *
 * Every zone page's default backing is the page the process owns at that
 * entry (_kos_dat_images[pid][page]): the seven-page preallocation already
 * reserves it, so a declared zone allocates nothing.
 *
 * A view (SYS_VIEW_PREPARE, kernel/syscall/xmem.c) is a record of the
 * pages one DATA zone shows for a range of an object, checked once; the
 * program opens and closes it through RST 28h (kos_map_op, view_ops.asm),
 * which writes exactly the zone's working entries.  The loader prepares
 * one view of each CODE segment in its CODE zone (kos_xmem_code_view):
 * the record is marked KOS_VIEW_CODE and KOS_VIEW_OPEN from preparation
 * until the process is released, so no data operation opens, closes or
 * releases it and its object cannot be freed; RST 28h EXEC ENTER and
 * LEAVE run it as activations (struct kos_act below).  The open views of
 * a DATA zone and the activations of a CODE zone stack: top[] names the
 * last one opened or entered, each record the one below it.  The records
 * are one pool for every process (kos_views, view_ops.asm).
 */

#ifndef KONAOS_KERNEL_MEMORY_MK2_VIEW_H
#define KONAOS_KERNEL_MEMORY_MK2_VIEW_H

#include "kos/types.h"
#include "process.h"

/* Zone ids 1..4: index id - 1 in both arrays. */
#define KOS_ZONES_MAX 4u

/* One row per pid. */
struct kos_zone_state {
	uint8_t plan[KOS_ZONES_MAX]; /* the EXE's zone bytes; 0: no zone      */
	uint8_t top[KOS_ZONES_MAX];  /* the view showing in the zone; 0: the
				      * default backing                       */
};

extern struct kos_zone_state kos_zone_state[PROCESS_TABLE_SIZE];

/* The view pool; a view id is (index << 3) | generation, never 0. */
#define KOS_VIEW_MAX       16u
#define KOS_VIEW_GEN_MASK  0x07u /* gen: the live generation 1-7, 0 free */
#define KOS_VIEW_LAST_SHIFT 3u   /* gen bits 3-5 of a free record: the last
				  * generation, so the next one differs   */
#define KOS_VIEW_CODE      0x08u /* a CODE segment's view (live records
				  * only: a free one keeps its last
				  * generation in bits 3-5); pinned open
				  * until the process is released        */
#define KOS_VIEW_HANDLER   0x40u /* opened inside an event handler       */
#define KOS_VIEW_OPEN      0x80u /* on its zone's stack                  */
#define KOS_VIEW_PAGES     6u    /* a zone is at most six pages          */

/* One view; view_ops.asm reads it at these offsets. */
struct kos_view {
	uint8_t gen;                  /* generation and flags (above)      */
	uint8_t pid;                  /* the owner                         */
	uint8_t zone;                 /* zone id 1-4                       */
	uint8_t below;                /* the view under it while open; 0:
				       * the program's own pages          */
	uint8_t object;               /* the object's table index          */
	uint8_t entry;                /* the zone's first working entry    */
	uint8_t count;                /* the zone's pages                  */
	uint8_t pages[KOS_VIEW_PAGES];/* the pages entry.. shows           */
};

extern struct kos_view kos_views[KOS_VIEW_MAX];

/* One invocation of a CODE view (RST 28h EXEC ENTER, view_ops.asm), a record
 * of one pool for every process.  A CODE zone's top names the last one
 * entered by its cookie, KOS_ACT_COOKIE | slot << 3 | generation, never
 * a view id (those are below 80h); each record names the one below it. */
#define KOS_ACT_MAX    16u
#define KOS_ACT_COOKIE 0x80u

struct kos_act {
	uint8_t gen;   /* the live generation 1-7; free: 0, with the last
			* generation in bits 3-5                         */
	uint8_t pid;   /* the owner                                     */
	uint8_t view;  /* the CODE view entered                         */
	uint8_t below; /* the zone's top under it: a cookie, or 0 (the
			* zone's own pages)                              */
};

extern struct kos_act kos_acts[KOS_ACT_MAX];

/* The running process's zone tops (kos_zone_state[pid].top) and its
 * kos_event_in_handler byte, for kos_map_op (view_ops.asm). */
extern uint8_t *kos_view_tops;
extern uint8_t *kos_view_handler;

/* Give `pid` the plan `zones` (KOS_ZONES_MAX bytes; null: no zones) with
 * every zone on its default backing.  This runs in cold set 1: `zones`
 * is never in a cold set's window. */
void kos_zone_plan_set(uint8_t pid, const uint8_t *zones);

/* Set kos_view_tops and kos_view_handler for the running process (after
 * process_running_pid changes). */
void kos_view_home(void);

/* During a syscall body: the caller's working entries `entry` (8-15) to
 * entry + count - 1 (count 1-8) show `pages` when the crossing returns.
 * The rest of the caller's map is kept exactly (open views and
 * activations): the map becomes the gate's own copy (kos_gate_image), or the
 * running image when it equals it, and the gate's return reloads the
 * bank.  Fixed (view_ops.asm): any body may call it. */
void kos_caller_patch(uint8_t entry, uint8_t count, const uint8_t *pages);

/* kernel/syscall/xmem.c (cold set 1).  Exit and rollback: every
 * activation and then every view of `pid` is free (its cookies and ids
 * stale) and its zone row is empty. */
void kos_view_release_process(uint8_t pid);

/* Every activation of `pid` is free (its cookies stale); other
 * processes' records - a suspended parent's - are untouched. */
void kos_act_release_process(uint8_t pid);

/* EVENT_RETURN (kernel/event/event_syscall.c): close, per zone and last
 * opened first, every view the running handler of `pid` left open, and
 * give the interrupted code's map the zone's view below or its own
 * pages. */
void kos_view_handler_close(uint8_t pid);

#endif
