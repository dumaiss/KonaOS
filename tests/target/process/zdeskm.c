/* The stand-in desktop with the transport that maps the shared page. */
#include "kos.h"
#include "../../../UserSoftware/KDesk/src/link.c"
#include "zones.h"
#define link_open(width, height) link_open(ZONE_PAGE, width, height)
#define ZDESK_LINK
#include "zdesk.c"
