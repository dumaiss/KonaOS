#include "kos.h"
#include "kos/key.h"
#include "kos/gfx.h"
int main(void)
{
    if (gfx_open() < 0) return 1;
    if (gfx_set_mode(GFX_MODE_512x212_16) < 0) return 2;
    return key_poll();
}
