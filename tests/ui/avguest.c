#include "kos.h"
#include "kos/gfx.h"
#include "kos/keyboard.h"
#include "kos/sound.h"

int main(void)
{
    static const struct ksound_write tone[] = {
        { KSOUND_TARGET_PSG0, 0x85 },
        { KSOUND_TARGET_PSG0, 0x20 },
        { KSOUND_TARGET_PSG0, 0x92 }
    };
    int rc=1, keys=keyboard_open();
    int sound=sound_open(1);
    if (keys>=0 && sound>=0 && !gfx_open()) {
        if (!gfx_set_mode(GFX_MODE_256x212_256) && !gfx_clear(0x24) &&
            sound_write(sound,tone,sizeof tone/sizeof tone[0])==sizeof tone/sizeof tone[0] &&
            !gfx_display_enable(1)) {
            int key;
            __asm__("_av_ready == .\n nop");
            do { key=keyboard_getc(keys); } while (key==-KOS_EAGAIN);
            rc=key=='X' ? 0 : 2;
        }
        gfx_close();
    }
    if (sound>=0 && sound_close(sound)<0) rc=3;
    if (keys>=0 && keyboard_close(keys)<0) rc=4;
    return rc;
}
