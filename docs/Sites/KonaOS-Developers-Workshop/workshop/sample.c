#include "kos.h"
#include "sample.h"

/* The caller supplies SAMPLE_SIZE bytes. Return their filled length. */
int sample_file(const char *path, unsigned char *bytes)
{
    FILE *in = fopen(path, "rb");
    unsigned int used = 0;
    int failed;

    if (in == 0) return -1;
    while (used < SAMPLE_SIZE) {
        unsigned int got = fread(bytes + used, 1, SAMPLE_SIZE - used, in);
        used += got;
        if (got == 0 || ferror(in)) break;
    }
    failed = ferror(in);
    if (fclose(in) < 0) failed = 1;
    return failed ? -1 : (int)used;
}
