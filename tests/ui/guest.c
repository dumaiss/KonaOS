/* Ordinary standalone SDK client. Input comes only from command-line arguments,
 * inherited handles, the keyboard and the containing folder. */
#include "kos.h"
#include "kos/console_render.h"
#define IN (*(volatile uint8_t *)KOS_STARTUP_STDIN)
#define OUT (*(volatile uint8_t *)KOS_STARTUP_STDOUT)
#define MARK(label) __asm__("_" #label " == .\n nop")
#define CHECK(expr) do { if (!(expr)) fail(__LINE__); } while (0)
static char cwd[KOS_PATH_MAX];
unsigned int failure;
static void fail(unsigned int line)
{
    failure=line;
    MARK(failed);
    exit(100);
}

int main(int argc, char **argv)
{
    char byte;
    unsigned char type;
    int h;
    const char *mode=argc ? (const char *)argv[0] : "";
    MARK(entered);
    if (!strcmp(mode,"ffff")) return -1;
    if (!strcmp(mode,"fffb")) return -5;
    if (!strcmp(mode,"cwd")) {
        CHECK(getcwd(cwd,sizeof cwd)>0 && !strcmp(cwd,"/fs/TOOL"));
        h=open("DATA.TXT",KFS_O_READ);
        CHECK(h>=0 && read(h,&byte,1)==1 && byte=='Y' && !close(h));
        CHECK(!chdir("/system"));
        MARK(relative);
    }
    if (!strcmp(mode,"mutate")) {
        CHECK(!unlink("/fs/GUEST.EXE"));
        CHECK(!rename("/fs/Y.TXT","/fs/A.TXT"));
        return 0;
    }
    if (!strcmp(mode,"file")) {
        h=open("/fs/OUT.TXT",KFS_O_CREATE|KFS_O_WRITE);
        CHECK(h>=0);
        OUT=h;
    }
    if (!strcmp(mode,"serial")) {
        h=bind("/dev/serial/0",0,&type);
        CHECK(h>=0 && type==KOS_TYPE_SERIAL);
        OUT=h;
    }
    if (!strcmp(mode,"absent")) IN=0;
    if (!strcmp(mode,"silent")) { CHECK(!console_start()); return 0; }
    if (!strcmp(mode,"first")) {
        CHECK(getchar()=='X');
        MARK(received);
    }
    if (!strcmp(mode,"blank")) {
        int status=1;
        CHECK(console_puts("OLD PIXELS\n")>0);
        CHECK(console_run("/fs/AV.EXE","",&status)==CONSOLE_FRESH && !status);
        MARK(fresh);
        return 0;
    }
    if (!strcmp(mode,"nested")) {
        int status=1;
        CHECK(!console_start());
        CHECK(!console_run("/fs/GUEST.EXE","invited",&status) && !status);
        MARK(resumed);
    }
    if (!strcmp(mode,"forward")) {
        struct kos_invitation inv;
        CHECK(!kos_exec_take(&inv) && inv.publisher_pid=='K');
        CHECK(!kos_exec_launch("/fs/GUEST.EXE","ordinary",&inv));
        return 0;
    }
    if (!strcmp(mode,"ordinary")) {
        static const unsigned char blank[KOS_EXEC_BYTES];
        CHECK(!memcmp((void *)KOS_EXEC_IN,blank,sizeof blank));
        MARK(uninvited);
        return 0;
    }
    if (!strcmp(mode,"invited")) {
        CHECK(*(uint8_t *)KOS_EXEC_IN==KOS_INVITATION_VERSION);
        MARK(invited);
    }
    if (!strcmp(mode,"semantic")) {
        static const uint8_t record[] = {
            KCONSOLE_RENDER_VERSION, 0, 11, 0,
            KCONSOLE_RENDER_TEXT, 7, 0, 2, 0, 1, 'R'
        };
        CHECK(console_puts("VISIBLE\n")>0);
        MARK(before_semantic);
        h=console_render(record,sizeof record);
        MARK(after_semantic);
        CHECK(h<0 && h!=-KOS_ENOTSUP);
        return 0;
    }
    if (!strcmp(mode,"fail") || !strcmp(mode,"failclose")) {
        CHECK(console_puts("VISIBLE\n")>0);
        OUT=0;
    }
    CHECK(console_puts("SHORT OUTPUT 17")==15);
    if (!strcmp(mode,"failclose")) { CHECK(console_close()<0); return 0; }
    if (!strcmp(mode,"close")) {
        CHECK(!console_close());
        MARK(closed);
        CHECK(console_puts("REOPEN")==6);
    }
    return 0;
}
