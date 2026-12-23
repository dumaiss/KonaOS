#include "kos.h"
#include "kos/timer.h"
#include "kos/key.h"
#include "kos/kres_konaos.h"
#include "kos/reader.h"
#include "kos/snd.h"

static unsigned char io_context;
static kres_container pack;
static kres_resource score;
static kos_reader_t reader;

/* Foreground clock. A late frame fails visibly instead of changing tempo. */
static int conduct(int timer)
{
    struct snd_ztr_status song;
    uint32_t last, now, period;
    unsigned int due;
    if (snd_ztr_prepare() != 0 || snd_timer_period(&period) < 0 ||
        period == 0 || timer_now(timer, &last) < 0 || snd_ztr_play() < 0)
        return 1;

    for (;;) {
        snd_ztr_service();
        if (snd_ztr_get_status(&song) < 0 || song.last_error < 0 ||
            song.underruns != 0) return 1;
        if (song.state == SND_ZTR_DONE) return 0;
        if (key_poll() == KEY_ESC) return 0;
        if (timer_now(timer, &now) < 0) return 1;
        due = 0;
        while (now - last >= period && due < 16) {
            last += period;
            ++due;
        }
        if (now - last >= period) return 1;
        if (due != 0 && snd_tick_ztr(due) < 0) return 1;
    }
}

static int perform(void)
{
    int result = 1;
    int timer = timer_open();
    if (timer < 0) return 1;
    if (snd_open() == 0) {
        if (snd_ztr_open(&reader) == 0) {
            result = conduct(timer);
            if (snd_ztr_stop() < 0) result = 1;
            snd_ztr_close();
        }
        snd_close();
    }
    if (unbind((unsigned char)timer) < 0) result = 1;
    return result;
}

int main(int argc, char **argv)
{
    int result = 1;
    if (argc != 1) {
        console_puts("usage: downbeat PACK.KPR\r\n");
        return 1;
    }
    kres_install(&kres_io_konaos_read, &io_context);
    if (kres_open(&pack, argv[0], KRES_OPEN_READ) == 0) {
        if (kres_get(&pack, "BELL.ZTR", &score, KRES_OPEN_READ) == 0) {
            if (kos_reader_from_kres(&reader, &score) == 0)
                result = perform();
            if (kres_rclose(&score) < 0) result = 1;
        }
        if (kres_close(&pack) < 0) result = 1;
    }
    console_puts(result ? "performance failed\r\n" : "finished\r\n");
    return result;
}
