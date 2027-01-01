/* Independently loaded foreground-starvation control. No gate or yield
 * after entry. The replay counts stores at the linked private address. */
#include "kos.h"

volatile unsigned int spin_counter;
int main(void)
{
	for (;;) ++spin_counter;
}
