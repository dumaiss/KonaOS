#include "kos.h"
#include "tui.h"
#include "sample.h"

static unsigned char sample[SAMPLE_SIZE];
static unsigned int counts[16];

static int draw(unsigned char bin)
{
    int status;
    tui_begin();
    status = tui_printf_xy(0, 0, "Band %x  Count %3u   ",
                           (unsigned int)bin, counts[bin]);
    if (tui_end() < 0) return -1;
    return status;
}

int main(int argc, char **argv)
{
    int n, i, status;
    unsigned char bin = 0;
    tui_key_t key;
    if (argc != 1) {
        console_puts("usage: ledger PATH\r\n");
        return 1;
    }
    n = sample_file(argv[0], sample);
    if (n < 0) return 1;
    for (i = 0; i < n; ++i) ++counts[sample[i] >> 4];
    if (tui_init() < 0) return 1;
    status = tui_clear();
    if (status >= 0) status = tui_puts_xy(0, 1, "Left / Right   Esc exits");
    while (status >= 0) {
        status = draw(bin);
        if (status < 0) break;
        key = tui_getkey();
        if (key == KEY_ESC) break;
        if (key == KEY_RIGHT && bin < 15) ++bin;
        if (key == KEY_LEFT && bin > 0) --bin;
    }
    if (tui_clear() < 0 || tui_flush() < 0) status = -1;
    tui_shutdown();
    return status < 0;
}
