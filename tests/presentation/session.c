#include "kos.h"
#include "kos/key.h"
#include "kos/event.h"
#include "../../user/sdk/gfx/src/gfx_internal.h"
#include "kos/gfx.h"
#include "kos/protocol.h"
#define MARK(name) __asm__("_" #name " == .\n nop")
#define TEST(x) do { if (!(x)) fail(__LINE__); } while (0)
#define SELF "/fs/session.exe"
unsigned int failure;
struct kos_invitation invitation;
static unsigned char stream[4096];
static unsigned char row[4];
static int status;
static void fail(unsigned int n)
{
    failure = n;
    MARK(failed);
    exit(100);
}
static void text(const char *s)
{
    TEST(console_puts(s) >= 0);
    TEST(!console_flush());
}
static void ignored(unsigned int n, unsigned int missed)
{
    (void)n;
    (void)missed;
}
int main(int argc, char **argv)
{
    unsigned int i; unsigned char col = 0;
    char mode = argc == 1 ? argv[0][0] : 0;
    if (mode == 'p') {
        TEST(!console_start());
        TEST(!key_pending());
        MARK(need_suffix);
        TEST(key_poll()==KEY_UP);
        TEST(key_pending()==1);
        return 41;
    }
    if (mode == 't' || mode == 'i') {
        int alias = xopen("KOS.TERM");
        unsigned char poison=0;
        TEST(alias > 0);
        if (mode == 'i') {
            TEST(xread(alias, 2, &poison, 1)==1);
            poison ^= 1;
        }
        TEST(xwrite(alias, mode=='i' ? 2 : 0, &poison, 1)==1);
        TEST(!xfree(alias));
        TEST(console_start()==-KOS_ESTALE);
        return 91;
    }
    if (mode == 'g') {
        TEST(!console_start());
        TEST(key_poll() == KEY_UP);
        TEST(!key_poll());
        MARK(grandchild);
        TEST(console_puts("G") == 1);
        return 73;
    }
    if (mode == 'c') {
        TEST(!console_start());
        TEST(key_pending() == 1);
        text("C");
        MARK(admitted);
        TEST(!console_run(SELF, "g", &status) && status == 73);
        TEST(!key_poll());
        MARK(child);
        TEST(console_puts("D") == 1);
        return -2;
    }
    if (mode == 'x') {
        TEST(!gfx_open());
        TEST(!gfx_set_mode(GFX_MODE_512x212_16));
        TEST(!gfx_fill_rect(0, 0, 512, 256, 7, GFX_OP_COPY));
        return 27;
    }
    if (mode == 'n') return 11;
    MARK(entry);
    if (mode == 'z') {
        int page = xalloc(8192,0);
        TEST(page > 0 && xpublish("KOS.TERM",page)<0);
        TEST(!xfree(page));
        TEST(kos_exec_take(&invitation) == KOS_INVITATION_VERSION);
        TEST(console_start()<0);
    } else if (mode == 'd') {
        TEST(!console_start());
        MARK(partial);
        TEST(!key_pending());
        TEST(!console_run(SELF,"p",&status) && status==41);
        TEST(key_poll()==KEY_ESC && key_poll()=='O' && key_poll()=='Z');
        TEST(!key_poll());
        TEST(!console_close());
    } else if (mode == 'a') {
        TEST(!console_start());
        TEST(console_run(SELF,"t",&status)==CONSOLE_FRESH && status==91);
        TEST(console_run(SELF,"n",&status)==-KOS_EBUSY);
        TEST(console_close()==-KOS_ESTALE);
    } else if (mode == 'h') {
        TEST(!console_start());
        TEST(console_run(SELF,"i",&status)==CONSOLE_FRESH && status==91);
        TEST(console_close()==-KOS_ESTALE);
    } else if (mode == 'u') {
        TEST(!console_start());
        TEST(!notify(gfx_state.video_handle, ignored));
        TEST(console_run(SELF,"n",&status)==-KOS_EIO);
        MARK(lost);
        TEST(console_pointer(1,1)<0);
        TEST(console_bitmap(0,0,row,4)<0);
        TEST(console_puts("BAD")==3 && console_flush()<0);
        MARK(denied);
        TEST(console_close()==-KOS_ESTALE);
    } else if (mode == 'b') {
        TEST(!gfx_open());
        TEST(!gfx_set_mode(GFX_MODE_512x212_16));
        TEST(console_start() == -KOS_EBUSY);
        TEST(!gfx_fill_rect(0, 0, 512, 256, 7, GFX_OP_COPY));
        gfx_close();
    } else if (mode == 's') {
        TEST(!console_start());
        text("REMOTE");
        TEST(console_bitmap(0, 0, row, 4) == -KOS_ENOTSUP);
        TEST(!console_run(SELF, "n", &status) && status == 11);
        TEST(!console_close());
    } else {
        TEST(!console_start());
        text("\033[2J\033[H");
        MARK(started);
        text("\033[?7l\033[85G\t\033[?7h\033[H");
        text("\033[7");
        text("mA\033[0mB");
        row[0] = 0x7a;
        TEST(!console_bitmap(16, 20, row, 4));
        MARK(pixels);
        TEST(key_pending() == 1);
        status = 777;
        TEST(console_run("", "", &status) == -2 && status == 777);
        TEST(console_run("/fs/missing.exe", "", &status) < 0 && status == 777);
        TEST(key_pending() == 1);
        TEST(!console_run(SELF, "n", &status) && status == 11);
        TEST(key_pending() == 1);
        TEST(!console_run(SELF, "c", &status) && status == -2);
        TEST(!key_poll());
        MARK(parent);
        TEST(!console_run(SELF, "n", &status) && status == 11);
        TEST(console_run(SELF, "x", &status) == 1 && status == 27);
        text("FRESH");
        MARK(fresh);
        stream[0]=1; stream[2]=144;
        for (i=4; i<144; i+=7) {
            stream[i]=1; stream[i+1]=7; stream[i+2]=col++;
            stream[i+3]=1; stream[i+5]=1; stream[i+6]='X';
        }
        stream[143-6]=0;
        TEST(console_render(stream,144)==-KOS_EINVAL);
        MARK(invalid);
        stream[143-6]=1;
        TEST(console_render(stream,144)==144);
        MARK(records);
        for (i=0; i<59; ++i) text("\r\n");
        MARK(scrolled);
        TEST(console_poll()==1);
        TEST(console_read((char *)0xfe,1)==-KOS_EINVAL);
        TEST(console_read((char *)row,1)==1 && *row=='S');
        text("MIRROR");
        TEST(console_render(stream,144)==-KOS_ENOTSUP);
        MARK(tee);
        TEST(console_close()==-KOS_ESTALE);
    }
    /* The actual publisher outlives every ordinary child. */
    {
        int alias = xopen("KOS.TERM");
        TEST(alias > 0 && !xfree(alias));
    }
    MARK(done);
    return 0;
}
