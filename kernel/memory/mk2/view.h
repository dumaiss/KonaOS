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
 * pages one zone shows for a range of an object, checked once; the
 * program opens and closes it through RST 28h (kos_map_op, far.asm),
 * which writes exactly the zone's working entries.  The open views of a
 * zone stack: top[] names the last one opened, each record the one below
 * it.  The records are one pool for every process (kos_views, far.asm).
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
#define KOS_VIEW_HANDLER   0x40u /* opened inside an event handler       */
#define KOS_VIEW_OPEN      0x80u /* on its zone's stack                  */
#define KOS_VIEW_PAGES     6u    /* a zone is at most six pages          */

/* One view; far.asm reads it at these offsets. */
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

/* The image the far window's handle-0 operation names as the working
 * bank's (far.asm): the running image while none of the running
 * process's zones shows a view, else 0 (the bank holds no image). */
extern uint8_t *kos_dat_home;

/* The running process's zone tops (kos_zone_state[pid].top) and its
 * kos_event_in_handler byte, for kos_map_op (far.asm). */
extern uint8_t *kos_view_tops;
extern uint8_t *kos_view_handler;

/* Give `pid` the plan `zones` (KOS_ZONES_MAX bytes; null: no zones) with
 * every zone on its default backing. */
void kos_zone_plan_set(uint8_t pid, const uint8_t *zones);

/* Set kos_dat_home, kos_view_tops and kos_view_handler for the running
 * process (after kos_dat_running and process_running_pid change). */
void kos_view_home(void);

/* During a syscall body: the caller's working entries `entry` (8-15) to
 * entry + count - 1 (count 1-8) show `pages` when the crossing returns.
 * The rest of the caller's map is kept exactly (open views, the far
 * window): the map becomes the gate's own copy (kos_gate_image), or the
 * running image when it equals it, and the gate's return reloads the
 * bank.  Fixed (far.asm): any body may call it. */
void kos_caller_patch(uint8_t entry, uint8_t count, const uint8_t *pages);

/* kernel/syscall/xmem.c (cold set 1).  Exit and rollback: every view of
 * `pid` is free (its ids stale) and its zone row is empty. */
void kos_view_release_process(uint8_t pid);

/* EVENT_RETURN (kernel/event/event_syscall.c): close, per zone and last
 * opened first, every view the running handler of `pid` left open, and
 * give the interrupted code's map the zone's view below or its own
 * pages. */
void kos_view_handler_close(uint8_t pid);

#endif
