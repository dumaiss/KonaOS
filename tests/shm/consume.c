/* Second client: finds the page by name and uses it at its own address. */
#include "shm.h"

static struct kview view;
static struct kos_xmem_info info;

int main(int argc, char **argv)
{
	volatile unsigned char *p;
	unsigned int i;
	int h;

	REQUIRE(argc == 1);
	h = xopen(argv[0]);
	REQUIRE(h > 0 && xopen(argv[0]) == h);
	REQUIRE(xinfo(h, &info) == 0 && info.type == KOS_XMEM_TYPE_SHARED);
	REQUIRE(info.requested == PAGE && info.allocated == PAGE && info.flags == 0u);
	REQUIRE(xpublish("OTHER", h) == -KOS_EINVAL);
	REQUIRE(xwithdraw(argv[0], h) == -KOS_EINVAL);
	REQUIRE(xview(h, 0ul, PAGE, ZONE_WIN, &view) == 0);
	REQUIRE(view.ptr == (void *)ZONE_WIN_BASE && view.length == PAGE);
	REQUIRE(vopen(&view) == 0);
	p = view.ptr;
	MARK(use_native);
	for (i = 0u; i < PAGE; ++i) {
		if (p[i] != (unsigned char)(i ^ (i >> 8) ^ 0xA5u)) {
			return 100;
		}
	}
	p[32] = 0x73;
	p[PAGE - 1u] = 0x5A;
	MARK(use_done);
	/* One of two acquisitions: the view stays usable. */
	REQUIRE(xfree(h) == 0 && p[32] == 0x73);
	p[33] = 0x9B;
	REQUIRE(xfree(h) == -KOS_EBUSY && p[33] == 0x9B);
	REQUIRE(vclose(&view) == 0 && xfree(h) == 0);
	REQUIRE(xfree(h) == -KOS_EINVAL && vopen(&view) == -KOS_EINVAL);
	/* A fresh acquisition after local retirement must not revive h.
	 * Leave the new handle live for the exit path to return. */
	{
		int fresh = xopen(argv[0]);
		unsigned char acquired[2];
		REQUIRE(fresh > 0 && fresh != h);
		REQUIRE(xread(fresh, 32ul, acquired, 2u) == 2);
		REQUIRE(acquired[0] == 0x73 && acquired[1] == 0x9B);
		REQUIRE(xfree(h) == -KOS_EINVAL);
	}
	return 0;
}
