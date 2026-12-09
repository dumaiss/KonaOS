#include "kos.h"
#include "kos/key.h"
#include "kos/gfx.h"
#include "sample.h"

static unsigned char bytes[SAMPLE_SIZE];

int main(int argc, char **argv)
{
    int n, status, i;
    if (argc != 1) {
        console_puts("usage: swatch PATH\r\n");
        return 1;
    }
    n = sample_file(argv[0], bytes);
    if (n < 0 || gfx_open() < 0) return 1;
    status = gfx_set_mode(GFX_MODE_512x212_16);
    if (status == 0) status = gfx_clear(0);
    if (status == 0) {
        gfx_begin();
        for (i = 0; i < n && status == 0; ++i) {
            status = gfx_fill_rect(16 + (i & 15) * 30,
                                   10 + (i >> 4) * 12,
                                   28, 10, bytes[i] >> 4, GFX_OP_COPY);
        }
        if (gfx_end() < 0) status = -1;
    }
    if (status == 0) status = gfx_wait();
    if (status == 0) status = gfx_display_enable(1);
    if (status == 0) key_get();
    gfx_close();
    return status < 0;
}
