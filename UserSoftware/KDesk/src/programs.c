/** The programs of the Applications menu. */
#include "desk.h"

#define INFO 512L /* APPINFO, see docs/app-sdk.md */
#define INFO_NAME 8u
/* A command of a program needs block only until it is done. */
#define path ((char *)block)
#define info path

struct program program[PROGRAMS];
uint8_t programs,unnamed;

/** In the order of what the menu shows. */
static void sort(void)
{
    uint8_t i,k;
    for (i=1; i<programs; ++i) {
        memcpy(block,&program[i],sizeof *program);
        for (k=i; k && strcmp(program[k-1].name,((struct program *)block)->name)>0; --k)
            memcpy(&program[k],&program[k-1],sizeof *program);
        memcpy(&program[k],block,sizeof *program);
    }
}

void launch_scan(void)
{
    struct kos_ns_entry *e=(struct kos_ns_entry *)block;
    static const char ends[]="appexettp";
    unsigned int cookie=0;
    const char *s;
    uint8_t n,i;
    programs=0;
    while (programs<PROGRAMS && list(FOLDER,&cookie,e,1)>0) {
        n=e->name_length;
        if ((e->flags & KOS_NS_ENTRY_CONTAINER) || n<6 || n>=sizeof program->file) continue;
        s=&e->name[n-5];
        if (s[0]!='.') continue;
        for (i=0; i<9; i+=3)
            if ((s[1]|32)==ends[i] && (s[2]|32)==ends[i+1] && (s[3]|32)==ends[i+2]) break;
        if (i==9) continue;
        (void)strlcpy(program[programs].file,e->name,sizeof program->file);
        (void)strlcpy(program[programs++].name,e->name,sizeof program->name);
    }
    unnamed=programs;
    sort();
}

/** Until then, and for a program without a valid one, the menu shows the name
 * of the file. The order changes only after the last one. */
void launch_name(void)
{
    struct program *p=&program[--unnamed];
    const char *s=strrchr(p->file,'.');
    int file,n;
    if ((s[1]|32)=='a') {
        (void)strlcpy(path,FOLDER "/",sizeof FOLDER+1);
        (void)strlcpy(path+sizeof FOLDER,p->file,sizeof p->file);
        file=open(path,0);
        if (file>=0) {
            n=seek(file,INFO,0)==INFO ? read(file,info,INFO_NAME+APP_NAME) : 0;
            (void)close(file);
            if (n==INFO_NAME+APP_NAME && !memcmp(info,"KAPP\1",5)) {
                for (s=info+INFO_NAME,n=0; n<APP_NAME && (uint8_t)s[n]>=32 && s[n]!=127; ++n) ;
                if (n && (n==APP_NAME || !s[n])) {
                    memcpy(p->name,s,n);
                    p->name[n]=0;
                }
            }
        }
    }
    if (!unnamed) sort();
}
