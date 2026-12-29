/* KonaOS per-process zone state on the Zephyr-80 board (kernel-private).
 *
 * Architecture 2.7.6: a program declares up to four data zones, runs of
 * consecutive logical pages 1..6 of its own mapping (formats/include/exe.h,
 * docs/exe-format.md).  The loader copies the EXE's zone bytes into the
 * program's row here; the row lives in the fixed region (system entries 1-2)
 * so every CODE selection can reach it.
 *
 * Every zone page's default backing is the page the process owns at that
 * entry (PROCESS(pid).home[page]): the seven-page preallocation already
 * reserves it, so a declared zone allocates nothing.
 *
 * A view (SYS_VIEW_PREPARE, kernel/syscall/xmem.c) is a record of the
 * pages one DATA zone shows for a range of an object, checked once; the
 * program opens and closes it through RST 28h (kos_map_op, view_ops.asm),
 * which writes exactly the zone's working entries.  The loader prepares
 * one view of each CODE segment in its CODE zone (kos_xmem_code_view):
 * its live generation reserves the row while the child loads. The row
 * is marked KOS_VIEW_CODE and KOS_VIEW_OPEN from successful finalization
 * until the process is released, so no data operation opens, closes or
 * releases it and its object cannot be freed; RST 28h EXEC ENTER and
 * LEAVE run it as activations (struct kos_act below).  The open views of
 * a DATA zone and the activations of a CODE zone stack: top[] names the
 * last one opened or entered, each record the one below it.  The records
 * are one pool for every process (kos_views, view_ops.asm).
 */

#ifndef KONAOS_KERNEL_MEMORY_SYSTEM_VIEW_H
#define KONAOS_KERNEL_MEMORY_SYSTEM_VIEW_H

#include "kos/types.h"
#include "process.h"
#include "view_layout.h"

/**
 * Return nonzero while foreground system CODE, DATA or a captured system
 * continuation remains live. Lifecycle uses this at ownership transfer
 * boundaries. The test does not map or change interrupt state.
 */
uint8_t kos_system_scopes_active(void);

/* Zone ids 1..4: index id - 1 in both arrays. */
#define KOS_ZONES_MAX 4u

/* The generated process record owns plan[4] and top[4]. */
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

/**
 * One nucleus page holds a 256-byte slice per process. The first 192
 * bytes contain sixteen 12-byte views, followed by sixteen three-byte
 * activations. Selecting the slice establishes ownership. Borrow DATA6
 * only for the operation, restoring the previous page before returning.
 * Native system views and activations use separate records.
 */
extern uint8_t kos_view_page;

/* Each ENTER links one activation to its predecessor by cookie. LEAVE
 * releases it in LIFO order. Free rows retain a wrapping generation.
 * Event handlers cannot enter CODE. Suspended parents keep their slice. */
#define KOS_ACT_MAX    16u
#define KOS_ACT_COOKIE 0x80u

/**
 * Borrowed pointer to running PID's DATA5 zone tops. Lifecycle refreshes
 * through kos_view_home before program mapping operations; no allocation or
 * independent lifetime.
 */
extern uint8_t *kos_view_tops;
/**
 * Borrowed pointer to running pid's common in-handler byte. Refreshed with
 * kos_view_tops; RST28 uses it to enforce handler ownership and forbid CODE
 * activation.
 */
extern uint8_t *kos_view_handler;

/**
 * Set validated pid's four plan bytes from borrowed zones, NULL for zero plan,
 * and clear all tops. Caller resolves old views/activations first; this
 * changes no DAT hardware. Serialized lifecycle call in the loader; zones
 * cannot be hidden in its window.
 */
void kos_zone_plan_set(uint8_t pid, const uint8_t *zones);

/**
 * Bind mapping pointers to process_running_pid after lifecycle changes it.
 * Out-of-range pid leaves previous pointers intact. System-context serialized
 * call; no errors, allocation, DAT write or IRQ-state change.
 */
void kos_view_home(void);

/**
 * Patch count caller working entries starting at entry during an open syscall
 * crossing. Caller validates entry=8..15, count=1..8, entry+count<=16 and
 * borrowed pages[count]. Fixed code copies the exact saved map, edits it,
 * canonicalizes identity to home only if all eight bytes equal and invalidates
 * working cache. Gate reloads on return; no immediate hardware mapping. System
 * context, serialized gate ownership, no validation/status.
 */
void kos_caller_patch(uint8_t entry, uint8_t count, const uint8_t *pages);

/**
 * Release pid activations, then view records and clear zone plan/tops during
 * rollback or exit through the XMEM manager. This requires
 * valid pid and serialized lifecycle with references no longer executing.
 * Other process rows survive; no failure return.
 */
void kos_view_release_process(uint8_t pid);

/**
 * Invalidate live activation cookies owned by pid while retaining last
 * generations; other processes remain live. Caller separately clears zone tops
 * and releases views/pages. System-context serialized teardown, no hardware
 * remap or IRQ-state change.
 */
void kos_act_release_process(uint8_t pid);

/**
 * During valid EVENT_RETURN with IRQs masked, close handler-owned DATA tops
 * last-opened-first per zone and patch the saved caller map to each
 * predecessor/home. Requires active gate, valid pid and coherent view chains;
 * interrupted pre-handler views remain. No status return; implemented in cold
 * set1 xmem.c.
 */
void kos_view_handler_close(uint8_t pid);

#endif
