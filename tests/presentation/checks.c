/** Card client exercising the real shell invitation, private hooks and SDK.
 * No shell, provider or launcher code is replaced by this test. */
#include "kos.h"
#include "kos/key.h"
#include "kos/mouse.h"
#include "tui.h"

#define MARK(label) __asm__("_" #label " == .\n nop")
#define CHECK(expr) do { if (!(expr)) fail(__LINE__); } while (0)
#define SELF "/fs/checks.exe"
#define OUT (*(volatile unsigned char *)KOS_STARTUP_STDOUT)
#define IN (*(volatile unsigned char *)KOS_STARTUP_STDIN)
unsigned int failure;
static unsigned char work[260];
static int status;
static char tail[3];

/** Stop for mapped diagnosis and preserve the source line. */
static void fail(unsigned int line)
{
    failure = line;
    MARK(failed);
    exit(100);
}

/** Flush each control fragment separately so no buffering can join it. */
static void send(const char *s)
{
    CHECK(console_puts(s) >= 0 && !console_flush());
}

/** Match exactly one key (plus replay for an invalid SS3). */
static void receive(char kind, int tui)
{
    int code = kind == 'a' ? KEY_UP : kind == 'b' ? KEY_ESC :
        kind == 'c' ? KEY_INSERT : kind == 'd' ? KEY_F1 :
        kind == 'f' ? 255 : KEY_ESC;
    CHECK((tui ? tui_pollkey() : key_poll()) == code);
    if (kind == 'e') CHECK(key_poll() == 'O' && key_poll() == 'Z');
    CHECK(!key_pending());
}

/** Offer and return staged decoder records with a real refusal in between. */
static int transfer(char role, char kind)
{
    int staged = kind != 'c' && kind != 'd';
    if (role == 'C') {
        CHECK(!tui_init());
        MARK(incoming);
        receive(kind, 1);
        tui_shutdown();
        MARK(outgoing);
        CHECK(key_pending() == staged);
        return -2;
    }
    tail[0] = 'C';
    tail[1] = kind;
    MARK(stage);
    CHECK(key_pending() == staged);
    status = 777;
    CHECK(console_run("/fs/missing.exe", "", &status)<0 && status==777);
    CHECK(key_pending() == staged);
    CHECK(!console_run(SELF,tail,&status) && status == -2);
    MARK(returned);
    receive(kind, 0);
    return 0;
}

/** Exercise active and clean tails of the final row, then a scroll window.
 * Last-cell writes must not advance the display origin. */
static void paint(int remote)
{
    struct tui_mouse ev;
    struct tui_size size;
    unsigned char x, y;
    CHECK(!tui_init() && !tui_get_size(&size));
    x = size.cols-1;
    y = size.rows-1;
    MARK(blank);
    CHECK(tui_putc_xy(0, y, 'A') == 1 && !tui_flush());
    MARK(left);
    CHECK(!tui_put_text(x,y,"X",1,0) && !tui_flush());
    MARK(right);
    CHECK(!tui_put_text(x,y,"X",1,1) && !tui_flush());
    MARK(inverted);
    CHECK(!tui_put_text(x,y,"Y",1,1) && !tui_flush());
    CHECK(!tui_put_text(0,y-1,"P",1,0) && !tui_flush());
    if (remote) {
        CHECK(tui_scroll_rows(y-1,2,TUI_SCROLL_UP) == -KOS_ENOTSUP);
        CHECK(tui_scroll_rows(y-1,2,TUI_SCROLL_DOWN) == -KOS_ENOTSUP);
        MARK(unsupported);
        CHECK(!tui_put_text(0,y-1,"A",1,0) && !tui_put_text(x,y-1,"Y",1,1));
        CHECK(!tui_put_text(0,y," ",1,0) && !tui_put_text(x,y," ",1,0) && !tui_flush());
    } else CHECK(!tui_scroll_rows(y-1,2,TUI_SCROLL_UP) && !tui_flush());
    MARK(upward);
    if (remote) {
        CHECK(!tui_put_text(0,y,"A",1,0) && !tui_put_text(x,y,"Y",1,1));
        CHECK(!tui_put_text(0,y-1," ",1,0) && !tui_put_text(x,y-1," ",1,0) && !tui_flush());
    } else CHECK(!tui_scroll_rows(y-1,2,TUI_SCROLL_DOWN) && !tui_flush());
    MARK(downward);
    if (remote) CHECK(tui_mouse_enable(0) == -KOS_ENOTSUP);
    else {
        CHECK(!tui_mouse_enable(0));
        MARK(mice);
        CHECK(!tui_pollkey());
        CHECK(tui_pollkey()==TUI_KEY_MOUSE && !tui_mouse_get(&ev));
        CHECK(ev.kind==TUI_MOUSE_PRESS && ev.buttons==1 && ev.pressed==1);
        CHECK(tui_pollkey()==TUI_KEY_MOUSE && !tui_mouse_get(&ev));
        CHECK(ev.kind==TUI_MOUSE_WHEEL && ev.wheel==-2 && ev.buttons==1);
        CHECK(tui_pollkey()==TUI_KEY_MOUSE && !tui_mouse_get(&ev));
        CHECK(ev.kind==TUI_MOUSE_MOVE && ev.buttons==1);
        CHECK(tui_pollkey()==TUI_KEY_MOUSE && !tui_mouse_get(&ev));
        CHECK(ev.kind==TUI_MOUSE_RELEASE && ev.released==1 && !ev.buttons);
        CHECK(tui_pollkey()==TUI_KEY_MOUSE && !tui_mouse_get(&ev));
        CHECK(ev.kind==TUI_MOUSE_PRESS && ev.pressed==1 && ev.released==1);
        MARK(mouse_end);
    }
    tui_shutdown();
}

/** Buffer two independent FILEs, including a full stream and raw NUL.
 * Leave all three callbacks live, then return a status using both bytes. */
static int files(void)
{
    unsigned int i;
    FILE *a = fopen("/fs/A.BIN","w");
    FILE *b = fopen("/fs/B.BIN","w");
    CHECK(a && b);
    for (i=0; i<512; ++i) CHECK(fputc((unsigned char)i, a) == (unsigned char)i);
    CHECK(!fputs("second",b));
    CHECK(console_puts("first-") == 6);
    MARK(pending);
    return 0x2345;
}

/** Post-admission route controls use real owned channels. Restore the
 * original private slots before giving the reply back to the shell. */
static void redirect(void)
{
    unsigned char in = IN, out = OUT;
    int a = open("/fs/IN.BIN", KFS_O_READ);
    int b = open("/fs/OUT.BIN", KFS_O_WRITE | KFS_O_CREATE | KFS_O_TRUNC);
    int s = bind("/dev/serial/0", 0, 0);
    CHECK(a>0 && b>0 && s>0);
    MARK(before_route);
    CHECK(key_pending()==1);
    MARK(routes);
    IN = a;
    OUT = b;
    CHECK(console_poll()==-KOS_ENOTSUP);
    CHECK(console_read((char *)work,3)==3 && !memcmp(work,"A\0Z",3));
    CHECK(console_write((char *)work,3)==3 && !console_flush());
    CHECK(console_run(SELF,"n",&status)==-KOS_ESTALE);
    IN = OUT = 0;
    CHECK(console_poll()==-KOS_EINVAL);
    CHECK(console_puts("drop")==4 && console_flush()<0);
    CHECK(!console_flush());
    MARK(absent);
    IN = s;
    OUT = b;
    CHECK(console_read((char *)work,1)==1 && *work=='S');
    IN = in;
    OUT = s;
    CHECK(console_read((char *)work,1)==1 && *work=='K');
    send("serial-only");
    IN = in;
    OUT = out;
    CHECK(!close(a) && !close(b) && !unbind(s));
    CHECK(key_poll()==KEY_UP && !key_pending());
    MARK(restored);
}

/** Check incoming custody, dispatch one synchronous case and let CRT
 * perform the final session close. */
int main(int argc, char **argv)
{
    char role;
    int i;
    CHECK(argc==1);
    role = argv[0][0];
    MARK(entry);
    if (role=='y') {
        CHECK(!console_start());
        send("ONCE");
        return -2;
    }
    if (role=='N') {
        CHECK(console_start()==-KOS_ESTALE);
        return 19;
    }
    CHECK(!console_start());
    MARK(active);
    if (role=='C' || role=='P') return transfer(role,argv[0][1]);
    if (role=='F') return files();
    if (role=='Y') {
        status = 777;
        CHECK(console_run(SELF,"y",&status)==CONSOLE_LOST && status==-2);
        CHECK(console_start()<0);
        MARK(no_custody);
        return status;
    }
    if (role=='D') {
        struct mouse_report report;
        int m = mouse_open();
        CHECK(m>0);
        MARK(degraded);
        CHECK(!mouse_read(m,&report) && !report.flags);
        CHECK(!mouse_read(m,&report) && !report.flags);
        for (i=0; i<4; ++i) CHECK(!mouse_read(m,&report) && !report.flags);
        MARK(backoff);
        CHECK(!mouse_read(m,&report) && report.flags==3 && report.dx==-5 && report.dy==9);
        CHECK(!unbind(m));
    }
    if (role=='R') redirect();
    if (role=='T' || role=='U') paint(role=='U');
    if (role=='B') {
        send("\033[2J\033[HABCD\033[");
        send("2D\033[7mX\033[0mY\033[2;85HQR");
        send("\033[4;1H12\b3\033[5;1H\tT");
        MARK(vt);
        send("\033[H");
        for (i=0;i<62;++i) {
            putchar('A'+(i>=52 ? i-52 : i>=26 ? i-26 : i));
            send("\r\n");
        }
        MARK(rolled);
    }
    if (role=='M' || role=='H' || role=='J') {
        send("ONE");
        MARK(prefix);
        CHECK(key_pending()==1);
        return role=='J' ? -KOS_ENOENT : -2;
    }
    if (role=='I') {
        MARK(scan);
        CHECK(!console_poll());
        MARK(bound);
        CHECK(console_poll()==1 && console_poll()==1);
        MARK(held);
        CHECK(console_read((char *)work,1)==1 && *work==255);
        CHECK(console_read((char *)work,1)==1 && *work=='Q');
        MARK(drained);
    }
    if (role=='E') {
        CHECK(console_run(SELF,"n",&status)==-KOS_EBUSY);
        MARK(exhausted);
    }
    if (role=='L') {
        memset(work,'Z',sizeof work);
        MARK(short_write);
        CHECK(console_write((char *)work,sizeof work)==128);
        MARK(short_end);
    }
    MARK(done);
    return 0;
}
