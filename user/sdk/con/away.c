/** Programs that need the whole display, started below the desktop's menu
 * bar. The program that starts one asks KView to close its drawing, holds the
 * display meanwhile and gives it back. */
#include "terminal.h"
#include "kos/fs.h"
#include "kos/screen_lock.h"

/** Offsets in the header of an EXE and its flag, see docs/exe-format.md. */
#define FLAGS 6u
#define TEXT 1u

/** An absent file is no reason to clear the screen. The kernel reports it. */
static uint8_t below(const char *path, uint32_t base)
{
    char head[FLAGS + 1u];
    int file, n;
    if (kos_next_launch) return 0;
    file = open(path, 0);
    if (file < 0) return 1;
    n = -1;
    if (seek(file, base, 0) >= 0) n = read(file, head, sizeof head);
    (void)close(file);
    return n != sizeof head || *head != 'K' || (head[FLAGS] & TEXT);
}

/** KView can have a menu open, so this has no limit. */
static void change(uint8_t away)
{
    struct kos_pid id = *(const struct kos_pid *)&KOS_SCREEN->desktop;
    KOS_SCREEN->away = away;
    (void)kos_notify(&id, KOS_SCREEN_WAKE);
    while (KOS_SCREEN->place == away && kos_alive(&id) == 1)
        (void)kos_wait_any(0, 0, 1, 0);
    con_rows = 0;
}

/** Where the text stopped that KView keeps. */
static struct terminal before;

int con_away(const char *path, uint32_t base)
{
    int rc;
    if (!con_below || below(path, base)) return 0;
    kos_screen_take();
    screen_suspend();
    kos_screen_give();
    before = term;
    (void)con_drop();
    change(1);
    rc = con_fresh(0);
    if (rc < 0) return con_back(rc, 0);
    return 1;
}

/** What a text program has left would be gone before anybody can read it. */
static void pause(void)
{
    static const char ask[] = "\r\nPress a key";
    char key;
    if (!con_shown() || con_type(kos_stdin_channel()) != KOS_TYPE_INPUT) return;
    (void)console_write(ask, sizeof ask - 1);
    if (console_flush() < 0) return;
    while (console_read(&key, 1) > 0) {}
    while (!console_read(&key, 1) && kos_wait_any(0, KOS_EV_INPUT, KOS_FOREVER, 0) >= 0) {}
}

int con_back(int rc, uint8_t ran)
{
    int again;
    uint8_t kept;
    if (!rc && ran) pause();
    (void)con_drop();
    change(0);
    kept = KOS_SCREEN->kept;
    again = con_fresh(kept ? &before : 0);
    if (rc < 0) return rc;
    if (again < 0) return again;
    return rc == CONSOLE_RESTART ? rc : kept ? 0 : CONSOLE_FRESH;
}
