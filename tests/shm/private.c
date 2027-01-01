/* Every private XMEM wrapper and no publication call. */
#include "shm.h"

int main(void)
{
	static struct kos_xmem_info info;
	static struct kview view;
	unsigned char byte = 0x37;
	int h = xalloc(PAGE, 0u);

	REQUIRE(h > 0 && xinfo(h, &info) == 0 && info.type == KOS_XMEM_TYPE_RUNTIME);
	REQUIRE(xwrite(h, 0ul, &byte, 1u) == 1 && xread(h, 0ul, &byte, 1u) == 1);
	REQUIRE(xview(h, 0ul, PAGE, ZONE_WIN, &view) == 0);
	REQUIRE(vopen(&view) == 0 && vclose(&view) == 0);
	REQUIRE(xfree(h) == 0);
	/* A distinct successful verdict without importing terminal publication. */
	return 83;
}
