/* First client: initializes one page, publishes it and runs the second. */
#include "shm.h"

static struct kview view;
static struct kos_xmem_info info;

static int refusals(void)
{
	int small = xalloc(512u, 0u);
	int units = xalloc(1u, KOS_XMEM_FLAG_UNITS);

	REQUIRE(small > 0 && units > 0);
	REQUIRE(xpublish("small", small) == -KOS_EINVAL);
	REQUIRE(xpublish("units", units) == -KOS_EINVAL);
	REQUIRE(xpublish("none", 0u) == -KOS_EINVAL);
	REQUIRE(xfree(small) == 0 && xfree(units) == 0);
	REQUIRE(xpublish("small", small) == -KOS_EINVAL);
	REQUIRE(xopen((const char *)0) == -KOS_EINVAL);
	REQUIRE(xopen("") == -KOS_EINVAL && xopen("123456789") == -KOS_EINVAL);
	REQUIRE(xopen("a/b") == -KOS_EINVAL && xopen("a b") == -KOS_EINVAL);
	REQUIRE(xopen("a_b.1234") == -KOS_ENOENT);
	return 0;
}

static int publication(void)
{
	volatile unsigned char *p;
	unsigned char byte = 0xD6;
	unsigned int i;
	int h, other, old, fresh;

	h = xalloc(PAGE, 0u);
	other = xalloc(PAGE, 0u);
	REQUIRE(h > 0 && other > 0);
	REQUIRE(xview(h, 0ul, PAGE, ZONE_WIN, &view) == 0 && vopen(&view) == 0);
	p = view.ptr;
	for (i = 0u; i < PAGE; ++i) {
		p[i] = (unsigned char)(i ^ (i >> 8) ^ 0xA5u);
	}
	MARK(pub_ready);
	REQUIRE(xwithdraw("a_b.1234", h) == -KOS_ENOENT);
	REQUIRE(xpublish("a_b.1234", h) == 0);
	MARK(pub_named);
	REQUIRE(xpublish("A_B.1234", other) == -KOS_EEXIST);
	REQUIRE(xpublish("second", h) == -KOS_EBUSY);
	REQUIRE(xwithdraw("a_b.1234", other) == -KOS_EINVAL);
	REQUIRE(xinfo(h, &info) == 0 && info.type == KOS_XMEM_TYPE_RUNTIME);
	REQUIRE(run("/fs/shmuse.exe", "A_b.1234") == 0);
	MARK(pub_native);
	if (p[32] != 0x73 || p[33] != 0x9B || p[PAGE - 1u] != 0x5A || p[0] != 0xA5u) {
		return 100;
	}
	MARK(pub_done);

	/* Withdrawal ends discovery, not the acquisition. */
	old = xopen("a_b.1234");
	REQUIRE(old > 0 && old != h && xwithdraw("a_b.1234", h) == 0);
	REQUIRE(xopen("a_b.1234") == -KOS_ENOENT);
	REQUIRE(xpublish("second", h) == -KOS_EBUSY);
	REQUIRE(xwrite(other, 32ul, &byte, 1u) == 1);
	REQUIRE(xpublish("a_b.1234", other) == 0);
	fresh = xopen("a_b.1234");
	REQUIRE(fresh > 0 && fresh != old);
	REQUIRE(xread(fresh, 32ul, &byte, 1u) == 1 && byte == 0xD6);
	REQUIRE(xread(old, 32ul, &byte, 1u) == 1 && byte == 0x73);
	REQUIRE(xfree(old) == 0 && xpublish("second", h) == 0);
	/* Releasing a source ends discovery too. The acquired bytes remain. */
	REQUIRE(xfree(other) == 0 && xopen("a_b.1234") == -KOS_ENOENT);
	REQUIRE(xread(fresh, 32ul, &byte, 1u) == 1 && byte == 0xD6);
	REQUIRE(xfree(fresh) == 0);
	REQUIRE(xfree(h) == -KOS_EBUSY && vclose(&view) == 0 && xfree(h) == 0);
	REQUIRE(xopen("second") == -KOS_ENOENT);
	return 0;
}

int main(void)
{
	int line = refusals();

	if (line == 0) {
		line = publication();
	}
	printf(line ? "shm: FAIL %d\r\n" : "shm: PASS\r\n", line);
	return line;
}
