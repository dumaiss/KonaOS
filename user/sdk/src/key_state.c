/** One foreground decoder per process, independently transferable even
 * when a writer never calls key_poll. */
#include "key_internal.h"
struct key_decoder decoder;
