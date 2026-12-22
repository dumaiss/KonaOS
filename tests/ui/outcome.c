/* With no arguments this is the FFFBh desktop status control. The test
 * driver passes "p" to exercise both outcomes on the real EXEC gate. */
#include "kos.h"
#define MARK(name) __asm__("_" #name " == .\n nop")
#define CHECK(x) do { if (!(x)) { failure=__LINE__; fail(); } } while (0)
unsigned int failure;
uint16_t status;
static char large[129];
static void fail(void)
{
    MARK(failed);
    exit(100);
}
int main(int argc,char **argv)
{
    static const char path[]="/fs/outcome.exe";
    static const uint16_t words[]={0,0x7fff,0x8000,0xffff,0xfffb};
    struct kos_invitation invitation;
    uint8_t i;
    if (!argc) return -KOS_ENOENT;
    if (argv[0][0]!='p') {
        if (argv[0][0]<'0' || argv[0][0]>'4') return 98;
        if (kos_exec_take(&invitation)) return 99;
        return words[argv[0][0]-'0'];
    }
    MARK(entry);
    for (i=0;i<5;++i) {
        char arg[2];
        arg[0]='0'+i;
        arg[1]=0;
        CHECK(kos_exec_status(path,arg,&status)==0 && status==words[i]);
        MARK(completed);
    }
    status=0x42a5;
    CHECK(kos_exec_status("/fs/missing.exe",0,&status)==-KOS_ENOENT);
    CHECK(status==0x42a5);
    CHECK(kos_exec_status(path,0,0)==-KOS_EINVAL);
    CHECK(kos_exec_status(0,0,&status)==-KOS_EINVAL);
    CHECK(kos_exec_status("","",&status)==-KOS_EINVAL);
    memset(large,'a',128);
    CHECK(kos_exec_status(large,0,&status)==-KOS_EINVAL);
    large[124]=0;
    CHECK(kos_exec_status(path,large,&status)==-KOS_EINVAL);
    CHECK(status==0x42a5);
    CHECK(!kos_exec_status(path,0,&status) && status==0xfffb);
    {
        static const uint8_t zeros[KOS_EXEC_BYTES];
        uint8_t *out=(uint8_t *)KOS_EXEC_OUT;
        status=0x42a5;
        memset(out,0xa5,KOS_EXEC_BYTES);
        CHECK(kos_exec_options(path,0,&status,2)==-KOS_EINVAL);
        CHECK(!memcmp(out,zeros,sizeof zeros) && status==0x42a5);
        memset(out,0xa5,KOS_EXEC_BYTES);
        CHECK(kos_exec_options(path,0,0,KOS_EXEC_PAUSE)==-KOS_EINVAL);
        CHECK(!memcmp(out,zeros,sizeof zeros));
        CHECK(kos_exec_options(path,large,&status,KOS_EXEC_PAUSE)==-KOS_EINVAL);
        CHECK(!memcmp(out,zeros,sizeof zeros) && status==0x42a5);
        CHECK(kos_exec_options("/fs/missing.exe",0,&status,KOS_EXEC_PAUSE)==-KOS_ENOENT);
        CHECK(!memcmp(out,zeros,sizeof zeros) && status==0x42a5);
        CHECK(!kos_exec_options(path,"3",&status,KOS_EXEC_PAUSE));
        CHECK(!memcmp(out,zeros,sizeof zeros) && status==0xffff);
    }
    MARK(done);
    return 0;
}
