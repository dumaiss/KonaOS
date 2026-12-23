#include "kos.h"
#define TEST(x) do { if (!(x)) fail(__LINE__); } while (0)
void fail(unsigned int n);
static unsigned char stream[4096];
static const char prefix[] = "PREFIX";
int caller(void)
{
    unsigned int i;
    unsigned char x = 0;
    TEST(console_puts(prefix) == 6);
    memset(stream, 'Z', sizeof stream);
    TEST(console_write((const char *)stream, 129) == 129);
    for (i=0; i<sizeof stream; ++i) TEST(stream[i] == 'Z');
    memset(stream, 0, sizeof stream);
    stream[0]=1; stream[2]=144;
    for (i=4; i<144; i+=7) {
        stream[i]=1; stream[i+1]=7; stream[i+2]=x++;
        stream[i+3]=5; stream[i+5]=1; stream[i+6]='T';
    }
    TEST(console_render(stream,144)==144);
    TEST(stream[143]=='T');
    stream[2]=0; stream[3]=16;
    /* 44*91 + 88 = 4092 bytes of complete TEXT records. */
    for (i=4; i<4096; i+=91) {
        unsigned char n = i==4008 ? 82 : 85;
        stream[i]=1; stream[i+1]=6+n; stream[i+2]=0;
        stream[i+3]=6; stream[i+4]=1; stream[i+5]=n;
        memset(stream+i+6, 'R', n);
    }
    TEST(console_render(stream,4096)==4096);
    TEST(stream[4095]=='R');
    TEST(printf("\033[9;1H%s-%04x", prefix, 0x1abc) > 0);
    TEST(!console_flush());
    return 0;
}
