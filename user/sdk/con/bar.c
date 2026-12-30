/** What a program tells the desktop while it runs below its menu bar. */
#include "terminal.h"
#include "kos/screen.h"

static void wake(void)
{
    struct kos_pid id = *(const struct kos_pid *)&KOS_SCREEN->desktop;
    (void)kos_notify(&id, KOS_SCREEN_WAKE);
}

void con_app(uint8_t use, uint8_t news)
{
    struct kos_pid id;
    (void)kos_self(&id);
    KOS_SCREEN->app = 0;
    *(struct kos_pid *)&KOS_SCREEN->owner = id;
    KOS_SCREEN->event = 0;
    KOS_SCREEN->app = use;
    /* It may not have seen the menus yet. */
    if (KOS_SCREEN->news < news) KOS_SCREEN->news = news;
    wake();
}

/** KView reads the keys from here on. */
void console_menu(void)
{
    if (!con_below) return;
    KOS_SCREEN->menu = KOS_SCREEN->call = 1;
    wake();
}
