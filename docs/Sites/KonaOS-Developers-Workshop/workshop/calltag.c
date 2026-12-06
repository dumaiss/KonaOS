#include "kos.h"

int main(int argc, char **argv)
{
    if (argc == 0) {
        console_puts("Station ready\r\n");
    } else {
        printf("Station %s ready\r\n", argv[0]);
    }
    return 0;
}
