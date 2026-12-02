/* KRES core: the slot store (libkres member).
 *
 * Which catalog index each of the caller's slots holds, and which slot
 * a resource to fill takes: an empty one first, then the caller's eviction
 * order (rank), the oldest use among equal ranks.  No policy of its
 * own and no memory beyond the caller's slot array.
 */

#include "kres_internal.h"

void kres_slots_init(struct kres_slots *s, struct kres_slot *slots,
		     uint8_t count)
{
	s->slot = slots;
	s->count = count;
	s->clock = 0u;
	memset(slots, 0, (uint16_t)count * sizeof(struct kres_slot));
}

int kres_slot_find(struct kres_slots *s, const kres_resource *r)
{
	uint8_t i;

	if (s == (struct kres_slots *)0 || r == (const kres_resource *)0 ||
	    r->open == 0u) {
		return -KOS_EINVAL;
	}
	for (i = 0u; i < s->count; ++i) {
		struct kres_slot *slot = &s->slot[i];

		if (slot->state == KRES_SLOT_READY &&
		    slot->key == r->entry_index) {
			slot->used = ++s->clock;
			return (int)i;
		}
	}
	return -KOS_ENOENT;
}

int kres_slot_claim(struct kres_slots *s, const kres_resource *r,
		    uint8_t (*rank)(void *ctx, uint8_t slot), void *ctx)
{
	uint8_t best = 0xFFu;
	uint8_t best_rank = KRES_SLOT_KEEP;
	uint16_t best_age = 0u;
	uint8_t i;

	if (s == (struct kres_slots *)0 || r == (const kres_resource *)0 ||
	    r->open == 0u) {
		return -KOS_EINVAL;
	}
	for (i = 0u; i < s->count; ++i) {
		const struct kres_slot *slot = &s->slot[i];
		uint8_t score;
		uint16_t age;

		if (slot->state == KRES_SLOT_EMPTY) {
			best = i;
			break;
		}
		score = rank != (uint8_t (*)(void *, uint8_t))0
				? rank(ctx, i) : 0u;
		if (score == KRES_SLOT_KEEP) {
			continue;
		}
		age = (uint16_t)(s->clock - slot->used);
		if (best == 0xFFu || score < best_rank ||
		    (score == best_rank && age > best_age)) {
			best = i;
			best_rank = score;
			best_age = age;
		}
	}
	if (best == 0xFFu) {
		return -KOS_EBUSY;
	}
	s->slot[best].key = r->entry_index;
	s->slot[best].state = KRES_SLOT_FILLING;
	s->slot[best].used = ++s->clock;
	return (int)best;
}

int kres_slot_ready(struct kres_slots *s, uint8_t slot)
{
	if (s == (struct kres_slots *)0 || slot >= s->count ||
	    s->slot[slot].state != KRES_SLOT_FILLING) {
		return -KOS_EINVAL;
	}
	s->slot[slot].state = KRES_SLOT_READY;
	return 0;
}

int kres_slot_drop(struct kres_slots *s, uint8_t slot)
{
	if (s == (struct kres_slots *)0 || slot >= s->count) {
		return -KOS_EINVAL;
	}
	s->slot[slot].state = KRES_SLOT_EMPTY;
	return 0;
}
