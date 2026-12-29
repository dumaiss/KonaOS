/* XMEM allocation, copy bounds, object ownership, page exhaustion, DATA views
 * and cleanup across child execution. The shell replay checks each outcome. */

#include "kos.h"
#include "../foreground.h"

#include "zones.h"
/* No mappable object: the rows that asked for one take a plain one, and
 * the window is a view of an 8 KiB anchor at the zone's base. */
#define APERTURE_BASE ZONE_WIN_BASE
#define APERTURE_END  (ZONE_WIN_BASE + 0x2000u)
#define APERTURE_MID  (APERTURE_BASE + 0x0800u)
#define BLK           512u

/* The stage tail. */
#define XMEM_STAGE_TAIL "stage"

/* Object slots in this process, including the console source. */
#define XMEM_OBJECTS 32u
/* One console publication source and two private anchors. */
#define XMEM_RESERVED 3u

#define CHILD_PATH   "/system/xmem_child.exe"
#define CHILD_STATUS 42
#define FAR_PATH     "/system/xmem_far.exe"
#define FAR_STATUS   43

/* The largest object: seven pages. */
#define LARGEST KOS_XMEM_MAX_OBJECT

static unsigned char pattern[BLK];
static unsigned char buf[BLK];
/* One entry per object the allocation loops hold: the object table's
 * size, so a loop always stops at KOS_ENOSPC. */
static unsigned int held[XMEM_OBJECTS];

static unsigned int checks;
static unsigned int failures;
/* Checks page/object ownership and cleanup across mapped calls. */
static int stage;
/* Free pages with the anchors live (counted in main). */
static unsigned int pages;

static void check(const char *label, int ok)
{
	++checks;
	if (!ok) {
		++failures;
		printf("xmem-selftest: FAIL %s\r\n", label);
		return;
	}
	printf("xmem-selftest: %s OK\r\n", label);
}

/* The object byte at offset `o` is (unsigned char)o, written and checked
 * in blocks so a whole 32 KiB object can be compared. */
static int fill_range(unsigned int handle, unsigned int base,
		      unsigned int length)
{
	unsigned int done = 0u;

	while (done < length) {
		unsigned int chunk = length - done;
		unsigned int i;

		if (chunk > BLK) {
			chunk = BLK;
		}
		for (i = 0u; i < chunk; ++i) {
			pattern[i] = (unsigned char)(base + done + i);
		}
		if (xwrite(handle, base + done, pattern, chunk) !=
		    (int)chunk) {
			return 0;
		}
		done += chunk;
	}
	return 1;
}

static int check_range(unsigned int handle, unsigned int base,
		       unsigned int length)
{
	unsigned int done = 0u;

	while (done < length) {
		unsigned int chunk = length - done;
		unsigned int i;

		if (chunk > BLK) {
			chunk = BLK;
		}
		if (xread(handle, base + done, buf, chunk) !=
		    (int)chunk) {
			return 0;
		}
		for (i = 0u; i < chunk; ++i) {
			if (buf[i] != (unsigned char)(base + done + i)) {
				return 0;
			}
		}
		done += chunk;
	}
	return 1;
}

static int fill_byte(unsigned int handle, unsigned int offset,
		     unsigned char value, unsigned int length)
{
	unsigned int i;

	for (i = 0u; i < length; ++i) {
		pattern[i] = value;
	}
	return xwrite(handle, offset, pattern, length) ==
	       (int)length;
}

static int check_byte(unsigned int handle, unsigned int offset,
		      unsigned char value)
{
	return xread(handle, offset, buf, 1u) == 1 &&
	       buf[0] == value;
}

/* Allocate `size`/`flags` until the kernel refuses and return the count.
 * The objects stay held, so the caller can assert the refusal and then
 * release them with release_held(). */
static unsigned int fill_until_full(unsigned int size, unsigned int flags)
{
	unsigned int count = 0u;
	int handle;

	while (count < XMEM_OBJECTS) {
		handle = xalloc(size, flags);
		if (handle < 1) {
			break;
		}
		held[count++] = (unsigned int)handle;
	}
	return count;
}

static void release_held(unsigned int count)
{
	unsigned int i;

	for (i = 0u; i < count; ++i) {
		(void)xfree(held[i]);
	}
}

/* The free pages: largest objects, then 8 KiB ones, all held until the
 * count is taken. */
static unsigned int count_pages(void)
{
	unsigned int big = 0u;
	unsigned int count = 0u;
	int handle;

	while (count < XMEM_OBJECTS) {
		handle = xalloc(LARGEST, 0u);
		if (handle < 1) {
			break;
		}
		held[count++] = (unsigned int)handle;
		++big;
	}
	while (count < XMEM_OBJECTS) {
		handle = xalloc(8192u, 0u);
		if (handle < 1) {
			break;
		}
		held[count++] = (unsigned int)handle;
	}
	release_held(count);
	return big * (LARGEST / 8192u) + (count - big);
}

/* Exercise every free physical page using existing unit objects. Distinct
 * object/page/byte patterns expose aliases beyond the 16-bit byte offset. */
static int pool_pattern(unsigned int handle, unsigned int units,
                        unsigned int seed, int verify)
{
    unsigned int page, offset, i;
    for (page = 0u; page < units; ++page) {
        for (offset = 0u; offset < 8192u; offset += BLK) {
            unsigned long address = (unsigned long)page * 8192ul + offset;
            for (i = 0u; i < BLK; ++i) {
                pattern[i] = (unsigned char)(((i & 1u) ? seed : page) +
                                            offset / BLK + i);
            }
            if (verify) {
                if (xread(handle, address, buf, BLK) != (int)BLK) return 0;
                for (i = 0u; i < BLK; ++i)
                    if (buf[i] != pattern[i]) return 0;
            } else if (xwrite(handle, address, pattern, BLK) != (int)BLK) {
                return 0;
            }
        }
    }
    return 1;
}

static void full_pool(void)
{
    unsigned int units[XMEM_OBJECTS];
    unsigned int count, left, i, round;
    int handle, ok;
    check("pool-spare-slot", (pages + 15u) / 16u + 1u <= XMEM_OBJECTS - XMEM_RESERVED);
    for (round = 0u; round < 2u; ++round) {
        console_puts("xmem-pool: begin\r\n");
        count = 0u;
        left = pages;
        ok = 1;
        while (left != 0u && count < XMEM_OBJECTS - XMEM_RESERVED - 1u) {
            unsigned int take = left > 16u ? 16u : left;
            handle = xalloc(take, KOS_XMEM_FLAG_UNITS);
            if (handle < 1) { ok = 0; break; }
            held[count] = (unsigned int)handle;
            units[count++] = take;
            left -= take;
        }
        check("pool-all-pages", ok && left == 0u);
        console_puts("xmem-pool: live\r\n");
        check("pool-page-refusal", xalloc(1u, KOS_XMEM_FLAG_UNITS) == -KOS_ENOSPC);
        for (i = 0u; i < count; ++i)
            if (!pool_pattern(held[i], units[i], i + round * 11u, 0)) ok = 0;
        for (i = 0u; i < count; ++i)
            if (!pool_pattern(held[i], units[i], i + round * 11u, 1)) ok = 0;
        check("pool-patterns", ok);
        /* Alternating holes and odd-sized replacements force a page list
         * across multiple released extents, while other objects stay live. */
        left = 0u;
        for (i = round; i < count; i += 2u) {
            left += units[i];
            (void)xfree(held[i]);
            held[i] = 0u;
        }
        while (left != 0u) {
            unsigned int take = left > 13u ? 13u : left;
            handle = xalloc(take, KOS_XMEM_FLAG_UNITS);
            if (handle < 1) { ok = 0; break; }
            for (i = 0u; i < XMEM_OBJECTS && held[i] != 0u; ++i) {}
            if (i == XMEM_OBJECTS) { ok = 0; break; }
            held[i] = (unsigned int)handle;
            units[i] = take;
            if (i >= count) count = i + 1u;
            left -= take;
        }
        console_puts("xmem-pool: fragmented\r\n");
        for (i = 0u; i < count; ++i)
            if (held[i] && !pool_pattern(held[i], units[i], i + 71u, 0)) ok = 0;
        for (i = 0u; i < count; ++i)
            if (held[i] && !pool_pattern(held[i], units[i], i + 71u, 1)) ok = 0;
        check("pool-fragmented", ok && left == 0u);
        for (i = 0u; i < count; ++i) {
            unsigned int slot = round ? count - i - 1u : i;
            if (held[slot]) (void)xfree(held[slot]);
            held[slot] = 0u;
        }
        console_puts("xmem-pool: end\r\n");
        check("pool-recovered", count_pages() == pages);
        for (i = 0u; i < XMEM_OBJECTS; ++i) held[i] = 0u;
    }
}

/* Ordinary pressure leaves enough capacity for the next existing lifecycle,
 * forcing its primary/segment/object pages to the upper end of the pool. */
static unsigned int hold_pressure(unsigned int leave)
{
    unsigned int left = pages > leave ? pages - leave : 0u;
    unsigned int count = 0u;
    while (left != 0u && count < XMEM_OBJECTS - XMEM_RESERVED - 1u) {
        unsigned int take = left > 16u ? 16u : left;
        int handle = xalloc(take, KOS_XMEM_FLAG_UNITS);
        if (handle < 1) break;
        held[count++] = (unsigned int)handle;
        left -= take;
    }
    return count;
}

static void fill_aperture(unsigned int base, unsigned int length,
			  unsigned char value)
{
	volatile unsigned char *p = (volatile unsigned char *)base;
	unsigned int i;

	for (i = 0u; i < length; ++i) {
		p[i] = value;
	}
}

static unsigned char read_aperture(unsigned int address)
{
	return *(volatile unsigned char *)address;
}

static void write_aperture_string(unsigned int address, const char *text)
{
	volatile unsigned char *p = (volatile unsigned char *)address;

	while (*text != '\0') {
		*p++ = (unsigned char)*text++;
	}
	*p = 0u;
}

/* Decimal digits of a handle and the far-segment field, for the child's
 * command tail: "<handle> <segment>".  This program declares no segments,
 * so the field is 0. */
static void child_tail(char *out, unsigned int handle)
{
	char digits[6];
	unsigned int count = 0u;

	do {
		digits[count++] = (char)('0' + handle % 10u);
		handle /= 10u;
	} while (handle != 0u);
	while (count != 0u) {
		*out++ = digits[--count];
	}
	*out++ = ' ';
	*out++ = '0';
	*out = '\0';
}

static int same(const char *a, const char *b)
{
	while (*a == *b) {
		if (*a == '\0') {
			return 1;
		}
		++a;
		++b;
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct kos_startup *boot = startup();
	const char *tail = (const char *)0;
	struct kos_xmem_info info;
	unsigned int anchor;
	unsigned int second;
	unsigned int count;
	unsigned int i;
	int handle;
	int status;

	/* The stage tail is the only accepted option. */
	if (argc == 1 && argv != (char **)0 && same(argv[0], XMEM_STAGE_TAIL)) {
		stage = 1;
		tail = XMEM_STAGE_TAIL;
	} else if (argc != 0) {
		console_puts("xmem-selftest: FAIL options\r\n");
		return 2;
	}

	if (console_start() < 0) return 1;
	console_puts("xmem-selftest: begin\r\n");
	/* Boot contract: version 1 with the empty tail; a stage run proves
	 * the option tail arrived byte-exact instead. */
	check("startup-version",
	      boot != (struct kos_startup *)0 && boot->version == 1u);
	check("startup-tail",
	      boot != (struct kos_startup *)0 &&
	      (tail == (const char *)0
		       ? boot->length == 0u
		       : (boot->length == 5u && same(boot->tail, tail))));
	check("console-write", console_write("=", 1u) == 1);

	/* Keep both anchors live throughout the admission and pressure checks. */
	handle = xalloc(8192u, KOS_XMEM_FLAG_NONE);
	anchor = (unsigned int)handle;
	handle = xalloc(8192u, KOS_XMEM_FLAG_NONE);
	second = (unsigned int)handle;
	check("anchor-alloc", anchor >= 1u && second >= 1u);

	info.requested = 0u;
	info.allocated = 0u;
	info.flags = 0u;
	info.type = 0u;
	info.reserved = 0u;
	check("anchor-info",
	      xinfo(anchor, &info) == 0 && info.requested == 8192u &&
	      info.allocated == 8192u && info.flags == KOS_XMEM_FLAG_NONE &&
	      info.type == KOS_XMEM_TYPE_RUNTIME);

	/* Sizes and rounding. */
	check("alloc-zero-rejected", xalloc(0u, 0u) == -KOS_EINVAL);
	check("alloc-flags-rejected", xalloc(64u, 0x4000u) == -KOS_EINVAL);
	/* The Zephyr-80 mappable bit is an unknown flag here. */
	check("alloc-mappable-rejected", xalloc(1u, 1u) == -KOS_EINVAL);
	check("alloc-oversized", xalloc(LARGEST + 1u, 0u) == -KOS_ENOSPC);

	handle = xalloc(1u, 0u);
	check("size-1",
	      handle >= 1 &&
	      xinfo((unsigned int)handle, &info) == 0 &&
	      info.requested == 1u && info.allocated == 8192u);
	(void)xfree((unsigned int)handle);
	handle = xalloc(8191u, 0u);
	check("size-8191",
	      handle >= 1 &&
	      xinfo((unsigned int)handle, &info) == 0 &&
	      info.allocated == 8192u);
	(void)xfree((unsigned int)handle);
	handle = xalloc(8192u, 0u);
	check("size-8192",
	      handle >= 1 &&
	      xinfo((unsigned int)handle, &info) == 0 &&
	      info.allocated == 8192u);
	(void)xfree((unsigned int)handle);
	handle = xalloc(8193u, 0u);
	check("size-8193",
	      handle >= 1 &&
	      xinfo((unsigned int)handle, &info) == 0 &&
	      info.requested == 8193u && info.allocated == 16384u);

	/* One object, every boundary: first byte, last byte, the slot
	 * boundary inside it and the whole 16384 bytes. */
	check("boundary-first",
	      fill_byte((unsigned int)handle, 0u, 0x11u, 1u) &&
	      check_byte((unsigned int)handle, 0u, 0x11u));
	check("boundary-last",
	      fill_byte((unsigned int)handle, 16383u, 0x22u, 1u) &&
	      check_byte((unsigned int)handle, 16383u, 0x22u));
	check("boundary-slot",
	      fill_byte((unsigned int)handle, 8192u - 32u, 0x33u, 64u) &&
	      check_byte((unsigned int)handle, 8192u - 32u, 0x33u) &&
	      check_byte((unsigned int)handle, 8192u + 31u, 0x33u));
	check("whole-object",
	      fill_range((unsigned int)handle, 0u, 16384u) &&
	      check_range((unsigned int)handle, 0u, 16384u));
	check("range-read-end",
	      xread((unsigned int)handle, 16384u, buf, 1u) ==
	      -KOS_EINVAL);
	check("range-read-straddle",
	      xread((unsigned int)handle, 16383u, buf, 2u) ==
	      -KOS_EINVAL);
	check("range-write-end",
	      xwrite((unsigned int)handle, 16384u, pattern, 1u) ==
	      -KOS_EINVAL);
	check("range-offset",
	      xread((unsigned int)handle, 0xF000u, buf, 1u) ==
	      -KOS_EINVAL);
	check("range-buffer",
	      xread((unsigned int)handle, 0u, (void *)0xE000u, 1u) ==
	      -KOS_EINVAL);
	{
		unsigned int old = (unsigned int)handle;

		(void)xfree(old);
		check("stale-free", xfree(old) == -KOS_EINVAL);
		handle = xalloc(8193u, 0u);
		check("stale-reused",
		      handle >= 1 && (unsigned int)handle != old);
		check("stale-read-live",
		      xread(old, 0u, buf, 1u) == -KOS_EINVAL);
		check("stale-info-live",
		      xinfo(old, &info) == -KOS_EINVAL);
		(void)xfree((unsigned int)handle);
	}

	/* The largest object (32 KiB; 56 KiB on) and no pre-zeroing. */
	handle = xalloc(LARGEST, 0u);
	check("largest-alloc",
	      handle >= 1 &&
	      xinfo((unsigned int)handle, &info) == 0 &&
	      info.allocated == LARGEST);
	check("largest-head",
	      fill_byte((unsigned int)handle, 0u, 0x44u, 1u) &&
	      check_byte((unsigned int)handle, 0u, 0x44u));
	check("largest-tail",
	      fill_byte((unsigned int)handle, LARGEST - 1u, 0x55u, 1u) &&
	      check_byte((unsigned int)handle, LARGEST - 1u, 0x55u));
	check("largest-whole",
	      fill_range((unsigned int)handle, 0u, LARGEST) &&
	      check_range((unsigned int)handle, 0u, LARGEST));
	(void)fill_byte((unsigned int)handle, 0u, 0x66u, 1u);
	(void)fill_byte((unsigned int)handle, LARGEST - 1u, 0x67u, 1u);
	(void)xfree((unsigned int)handle);
	handle = xalloc(LARGEST, 0u);
	check("no-zeroing",
	      handle >= 1 &&
	      check_byte((unsigned int)handle, 0u, 0x66u) &&
	      check_byte((unsigned int)handle, LARGEST - 1u, 0x67u));
	(void)xfree((unsigned int)handle);

	/* Checks page/object ownership and cleanup across mapped calls. */
	{
		unsigned int multi[5];
		int ok = 1;
		int j;

		for (i = 0u; i < 5u; ++i) {
			handle = xalloc(8192u, 0u);
			if (handle < 1) {
				ok = 0;
				handle = 0;
			}
			multi[i] = (unsigned int)handle;
		}
		check("multi-alloc", ok);
		if (ok) {
			for (i = 0u; i < 5u; ++i) {
				(void)fill_byte(multi[i], 0u,
						(unsigned char)(0x70u + i),
						64u);
				(void)fill_byte(multi[i], 8191u,
						(unsigned char)(0x80u + i),
						1u);
			}
			ok = 1;
			for (i = 0u; i < 5u; ++i) {
				if (!check_byte(multi[i], 0u,
						(unsigned char)(0x70u + i)) ||
				    !check_byte(multi[i], 8191u,
						(unsigned char)(0x80u + i))) {
					ok = 0;
				}
			}
			check("multi-contents", ok);
			ok = 1;
			for (i = 0u; i < 5u; ++i) {
				for (j = (int)i + 1; j < 5; ++j) {
					if (multi[i] == multi[j]) {
						ok = 0;
					}
				}
			}
			check("multi-distinct", ok);
			for (i = 0u; i < 5u; ++i) {
				(void)xfree(multi[i]);
			}
		}
	}

	/* Checks page/object ownership and cleanup across mapped calls. */
	pages = count_pages();
	for (i = 0u; i < XMEM_OBJECTS; ++i) held[i] = 0u;
	full_pool();
	count = fill_until_full(8192u, 0u);
	check("fill-pages",
	      pages >= 4u &&
	      count == ((pages < XMEM_OBJECTS - XMEM_RESERVED) ? pages
						     : XMEM_OBJECTS - XMEM_RESERVED));
	check("exhaustion-pages", xalloc(8192u, 0u) == -KOS_ENOSPC);
	/* Every other page back: the free pages are scattered, and one
	 * object of all of them (up to the largest) still works whole. */
	{
		unsigned int freed = 0u;
		unsigned int size;

		for (i = 0u; i < count && freed < LARGEST / 8192u; i += 2u) {
			(void)xfree(held[i]);
			held[i] = 0u;
			++freed;
		}
		size = freed * 8192u;
		handle = xalloc(size, 0u);
		check("scattered-alloc", handle >= 1);
		check("scattered-whole",
		      handle >= 1 &&
		      fill_range((unsigned int)handle, 0u, size) &&
		      check_range((unsigned int)handle, 0u, size));
		if (handle >= 1) {
			(void)xfree((unsigned int)handle);
		}
		for (i = 0u; i < count; ++i) {
			if (held[i] != 0u) {
				(void)xfree(held[i]);
			}
		}
	}

	/* Exhaustion: 16 KiB objects take the pages two by two. */
	count = fill_until_full(16384u, 0u);
	check("exhaustion-16k-count", count == ((pages / 2u < XMEM_OBJECTS - XMEM_RESERVED) ? pages / 2u : XMEM_OBJECTS - XMEM_RESERVED));
	check("exhaustion-16k",
	      xalloc(16384u, 0u) == -KOS_ENOSPC);
	release_held(count);
	handle = xalloc(16384u, 0u);
	check("exhaustion-16k-refill", handle >= 1);
	(void)xfree((unsigned int)handle);

	/* Checks page/object ownership and cleanup across mapped calls. */
	if (stage == 0 && pages >= XMEM_OBJECTS - XMEM_RESERVED) {
		unsigned int plain = fill_until_full(8192u, 0u);
		unsigned int top = 0u;
		unsigned int old;
		int ok = 1;

		count = plain;
		while (count < XMEM_OBJECTS) {
			handle = xalloc(8192u, KOS_XMEM_FLAG_NONE);
			if (handle < 1) {
				break;
			}
			held[count++] = (unsigned int)handle;
		}
		check("objects-32", count + XMEM_RESERVED == XMEM_OBJECTS);
		check("objects-33-refused",
		      xalloc(8192u, KOS_XMEM_FLAG_NONE) == -KOS_ENOSPC &&
		      xalloc(1u, 0u) == -KOS_ENOSPC);
		for (i = 0u; i < count; ++i) {
			if (xinfo(held[i], &info) != 0 ||
			    info.allocated != 8192u) {
				ok = 0;
			}
			if (held[i] > top) {
				top = held[i];
			}
		}
		check("objects-handles", ok && top > 0xFFu);
		/* The last plain object has an index past 15. */
		old = (plain != 0u) ? held[plain - 1u] : 0u;
		(void)xfree(old);
		handle = xalloc(8192u, KOS_XMEM_FLAG_NONE);
		if (plain != 0u) {
			held[plain - 1u] =
				(handle >= 1) ? (unsigned int)handle : 0u;
		}
		check("objects-reuse",
		      old > 0xFFu && handle >= 1 &&
		      ((unsigned int)handle >> 4) == (old >> 4) &&
		      (unsigned int)handle != old);
		/* Stale, and a handle wider than nine bits is no alias. */
		check("objects-stale",
		      xinfo(old, &info) == -KOS_EINVAL &&
		      handle >= 1 &&
		      xinfo((unsigned int)handle + 0x1000u, &info) ==
		      -KOS_EINVAL);
		release_held(count);
	}

	/* The window: views of the anchors in the zone `win`, direct access,
	 * buffer identity, an exec from inside the view, replace, close. */
	{
		struct kview va;
		struct kview vb;
		struct kview vx;

		va.id = 0u;
		vb.id = 0u;
		check("view-prepare",
		      xview(anchor, 0ul, 8192u, ZONE_WIN, &va) == 0 &&
		      va.ptr == (void *)APERTURE_BASE && va.length == 8192u);
		check("view-second",
		      xview(second, 0ul, 8192u, ZONE_WIN, &vb) == 0 &&
		      vb.id != 0u && vb.id != va.id);
		check("view-past-object",
		      xview(anchor, 8192ul, 1u, ZONE_WIN, &vx) == -KOS_EINVAL);
		check("aperture-open", vopen(&va) == 0);
		fill_aperture(APERTURE_BASE, APERTURE_END - APERTURE_BASE,
			      0x77u);
		check("aperture-direct",
		      read_aperture(APERTURE_BASE) == 0x77u &&
		      read_aperture((APERTURE_BASE + 0x0F00u)) == 0x77u &&
		      read_aperture(APERTURE_MID) == 0x77u &&
		      read_aperture(APERTURE_END - 1u) == 0x77u);
		check("aperture-xmem-read",
		      xread(anchor, 0x0F00ul, buf, BLK) == (int)BLK &&
		      buf[0] == 0x77u && buf[BLK - 1u] == 0x77u);

		/* Buffer identity: a syscall buffer in the open view is the
		 * object, never the program's own memory at that address. */
		fill_aperture((APERTURE_BASE + 0x1800u), 64u, 0x91u);
		check("identity-write",
		      xwrite(anchor, 0x1000ul, (void *)(APERTURE_BASE + 0x1800u), 64u) == 64 &&
		      xread(anchor, 0x1000ul, buf, 64u) == 64 &&
		      buf[0] == 0x91u && buf[63] == 0x91u);
		check("identity-read",
		      xread(anchor, 0x1000ul, (void *)(APERTURE_BASE + 0x1900u), 64u) == 64 &&
		      read_aperture((APERTURE_BASE + 0x1900u)) == 0x91u &&
		      read_aperture((APERTURE_BASE + 0x193Fu)) == 0x91u &&
		      check_byte(anchor, 0x1900u, 0x91u));

		/* Exec from inside the view: the path lives in it.  The child
		 * starts on its own pages, the view comes back open and the
		 * objects the child leaks are released at its exit. */
		{
			char tail[8];
			unsigned int after;

			child_tail(tail, anchor);
			write_aperture_string((APERTURE_BASE + 0x0100u), CHILD_PATH);
			count = hold_pressure(16u);
			console_puts("xmem-pressure: child\r\n");
			status = foreground((const char *)(APERTURE_BASE + 0x0100u), tail);
			check("exec-status", status == CHILD_STATUS);
			check("exec-view-restored", vopen(&va) == -KOS_EBUSY);
			check("exec-parent-object-intact",
			      read_aperture(APERTURE_BASE) == 0x77u &&
			      read_aperture((APERTURE_BASE + 0x0F00u)) == 0x77u &&
			      read_aperture(APERTURE_MID) == 0x77u &&
			      read_aperture(APERTURE_END - 1u) == 0x77u);
			release_held(count);
			after = count_pages();
			check("exec-child-released", after == pages);
		}

		/* Replace: the second anchor's view takes the first's place
		 * and back, each in one operation. */
		buf[0] = 0x55u;
		(void)xwrite(second, 0ul, buf, 1u);
		check("view-replace",
		      vreplace(&va, &vb) == 0 &&
		      read_aperture(APERTURE_BASE) == 0x55u &&
		      vreplace(&vb, &va) == 0 &&
		      read_aperture(APERTURE_BASE) == 0x77u &&
		      vreplace(&vb, &va) == -KOS_EBUSY);
		check("aperture-close",
		      vclose(&va) == 0 && vclose(&va) == -KOS_EINVAL &&
		      vfree(&va) == 0 && vfree(&vb) == 0);
	}


	/* Checks page/object ownership and cleanup across mapped calls. */
	if (stage == 0) {
		unsigned int before = count_pages();

		count = hold_pressure(40u);
		console_puts("xmem-pressure: far\r\n");
		status = foreground(FAR_PATH, "");
		check("far-program-status", status == FAR_STATUS);
		release_held(count);
		check("far-program-released", count_pages() == before);
	}

	/* Checks page/object ownership and cleanup across mapped calls. */
	check("hold-anchors",
	      xinfo(anchor, &info) == 0 &&
	      xinfo(second, &info) == 0);

	printf("xmem-selftest: %u checks, %u failures\r\n", checks,
		   failures);
	if (failures == 0u) {
		console_puts("xmem-selftest: PASS\r\n");
	} else {
		console_puts("xmem-selftest: FAIL\r\n");
	}
	return (failures == 0u) ? 0 : 1;
}
