#include "kos.h"
#include "sample.h"

static unsigned char sample[SAMPLE_SIZE];
static unsigned int counts[16];

int main(int argc, char **argv)
{
    int i, n;
    if (argc != 1) {
        console_puts("usage: nibbles PATH\r\n");
        return 1;
    }
    n = sample_file(argv[0], sample);
    if (n < 0) {
        console_puts("sample failed\r\n");
        return 1;
    }
    for (i = 0; i < n; ++i) ++counts[sample[i] >> 4];
    for (i = 0; i < 16; ++i)
        printf("%x  %u\r\n", (unsigned int)i, counts[i]);
    return 0;
}
