/* KRES: the KonaOS edition's install pieces (libkres).
 *
 * The platform glue installs one of the two io tables once, before the
 * first container call:
 *
 * - readers: kres_install(&kres_io_konaos_read, &ctx) — no mutation
 *   member and no XMEM is linked; lookups read the sorted catalog one
 *   512-byte record at a time;
 * - writers: kres_install_mut(&kres_io_konaos, &kres_cache_xmem,
 *   &ctx) — the full adapter, the mutation machinery and the XMEM
 *   catalog store.
 *
 * The catalog store holds a writable container's (or the builder's)
 * whole catalog in 16 KiB XMEM chunks of 256 entries, allocated as the
 * catalog grows and freed at close.
 */

#ifndef KOS_KRES_KONAOS_H
#define KOS_KRES_KONAOS_H

#include "kos/kres.h"

/* The read side: open/close/size/read/seek/sync; the mutation-side
 * slots are NULL. */
extern const struct kres_io kres_io_konaos_read;

/* The full adapter, over the SDK file API.  A write beyond the
 * physical end extends the file with zero records; `truncate` shrinks
 * only; the compaction swap names map to 8.3. */
extern const struct kres_io kres_io_konaos;

/* The catalog store in XMEM: up to 16 chunks of 16 KiB (4,096
 * entries) per store, two stores (a compaction's source and target). */
extern const struct kres_cache kres_cache_xmem;

/* The catalog cache in an XMEM object (kres_cache_catalog): `ctx` is
 * a struct kres_xspan naming the object and the cache's first byte in
 * it; kres_catalog_bytes gives the size to allocate.  kres_span_xmem
 * reaches it by xread/xwrite.  On Zephyr-80 Mk2 kres_span_xview also
 * shows it through views the span prepares in the caller's data zone
 * `zone` (one at a time, freed before the call returns), so the cache
 * is built in place: the catalog read straight into the object in
 * multi-record reads and the hash table entered there.  struct kview
 * is kos.h's (kos/xmem.h): include kos.h first. */
struct kres_xspan {
	unsigned int handle;
	uint32_t base;
#if defined(KOS_BOARD_MK2)
	unsigned char zone;
	struct kview view;
#endif
};

extern const struct kres_span kres_span_xmem;

#if defined(KOS_BOARD_MK2)
extern const struct kres_span kres_span_xview;

/* The stepwise loader into an XMEM object (Zephyr-80 Mk2): `length`
 * bytes of `r` from `offset` go to the object `handle` from byte `at`,
 * through a view the loader prepares in the caller's data zone `zone`.
 * Each step opens the view, reads and closes it (it never crosses the
 * view's end), so the zone shows between steps what it showed before;
 * the load prepares the next view when it reaches the end of one and
 * frees it at the end or at kres_load_cancel.  The view is one of the
 * system's views while the load runs.  Steps and cancel are
 * kres_load_step(&x->load, max) and kres_load_cancel(&x->load).
 *
 * Between steps `view` is prepared and closed, and x->load.dst is the
 * view address past the last step's bytes: the caller opens the view
 * (vopen(&x->view)) to read what the step loaded, e.g. to upload it,
 * and closes it before the next step.  `flags` KRES_XLOAD_KEEP keeps
 * the view after the step that completes the load, so the last step's
 * bytes are read the same way; kres_load_cancel then frees it. */
struct kres_xload {
	struct kres_load load;   /* first: the core's descriptor */
	unsigned int handle;
	uint32_t origin;         /* the object offset of the first byte */
	uint32_t length;
	uint32_t view_at;        /* the object offset the view starts at */
	unsigned char zone;
	unsigned char flags;
	struct kview view;
};

#define KRES_XLOAD_KEEP 0x01u   /* keep the view after the last step */

int kres_xload_begin(struct kres_xload *x, const kres_resource *r,
		     uint32_t offset, uint32_t length, unsigned int handle,
		     uint32_t at, unsigned char zone, unsigned char flags);

/* One step of a load begun with KRES_XLOAD_KEEP whose bytes stay
 * shown: kres_load_step, then the view opened and *data the step's
 * first byte, for the caller to read (e.g. to upload it); the caller
 * closes the view (vclose(&x->view)) before the next step.  Returns as
 * kres_load_step: the bytes, 0 once complete (nothing opened), or a
 * negated error. */
int kres_xload_show(struct kres_xload *x, uint16_t max,
		    const uint8_t **data);

/* The resource `name` of `c` whole into the object `handle` from byte
 * `at`, through a view in the data zone `zone` (freed before the
 * return): its size (0 for an empty one), -KOS_ENOENT without it,
 * -KOS_ENOSPC when it is longer than `max` (at most 32,767), or a
 * negated error. */
int kres_xget(kres_container *c, const char *name, unsigned int handle,
	      uint32_t at, uint16_t max, unsigned char zone);
#endif

#endif /* KOS_KRES_KONAOS_H */
