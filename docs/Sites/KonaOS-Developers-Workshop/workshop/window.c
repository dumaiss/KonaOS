#include "kos.h"
#include "zones.h"

extern unsigned int sum_row(const unsigned char *row) __banked;

int main(void)
{
    unsigned int i, sum = 0;
    struct kview view;
    int failed = 1;
    int handle = xalloc(16, 0);
    if (handle < 0) return 1;
    if (xview(handle, 0ul, 16, ZONE_WORK, &view) == 0) {
        if (vopen(&view) == 0) {
            unsigned char *row = (unsigned char *)view.ptr;
            for (i = 0; i < 16; ++i) row[i] = (unsigned char)i;
            sum = sum_row(row);
            if (vclose(&view) < 0) return 1;
            failed = sum != 120;
        }
        if (vfree(&view) < 0) return 1;
    }
    if (xfree(handle) < 0) return 1;
    if (!failed) printf("row sum = %u\r\n", sum);
    return failed;
}
