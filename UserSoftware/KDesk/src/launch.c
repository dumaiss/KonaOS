/** Starting programs, and collecting them. */
#include "desk.h"
#include "kos/app.h"
#include "kos/kres_konaos.h"

#define FOLDER "/fs/apps"
#define ZSHELL "/system/shell.exe"

char names[PROGRAMS][NAME_BYTES];
uint8_t programs;
char alert[64];
static const char shell_name[]="ZShell";

/** What will run, chosen while the desktop still has the screen. */
static struct {
    char path[KOS_PATH_MAX],cwd[KOS_PATH_MAX];
    const char *name;
    uint8_t app,resolved;
    struct app_extent image;
} job;
/** Programs that KView started and must collect. Slot zero is never one. */
static struct kos_pid started[WINDOWS];

void launch_scan(void)
{
    static struct kos_ns_entry e;
    unsigned int cookie=0;
    const char *s;
    uint8_t n,i;
    programs=0;
    while (programs<PROGRAMS && list(FOLDER,&cookie,&e,1)>0) {
        n=e.name_length;
        if ((e.flags & KOS_NS_ENTRY_CONTAINER) || n<6) continue;
        s=&e.name[n-5];
        if (s[0]!='.' || ((s[1]|32)!='a' && (s[1]|32)!='e')) continue;
        if (((s[1]|32)=='a' && ((s[2]|32)!='p' || (s[3]|32)!='p')) ||
            ((s[1]|32)=='e' && ((s[2]|32)!='x' || (s[3]|32)!='e'))) continue;
        /* Keep the names in order. */
        for (i=programs++; i && strcmp(names[i-1],e.name)>0; --i)
            memcpy(names[i],names[i-1],NAME_BYTES);
        memcpy(names[i],e.name,NAME_BYTES);
    }
}

/** Say in one line what went wrong. */
static void complain(int rc)
{
    const char *why="Read error";
    char *p=alert;
    switch (rc) {
    case -KOS_ENOENT: why="Not found"; break;
    case -KOS_EBOARD: why="Wrong board"; break;
    case -KOS_ENOSPC: case -KOS_EMFILE: why="Out of resources"; break;
    case -KOS_EBUSY: why="Busy"; break;
    case -KOS_ESTALE: case -KOS_ENODEV: why="Media unavailable"; break;
    case -KRES_E_BAD: why="Invalid APP"; break;
    case -KOS_EINVAL: why="Invalid EXE"; break;
    }
    p+=strlcpy(p,job.name,32);
    p+=strlcpy(p,": ",3);
    (void)strlcpy(p,why,24);
}

/** Programs find their own folder as the current one. */
static int enter(void)
{
    int rc=getcwd(job.cwd,sizeof job.cwd);
        if (rc<0) return rc;
    return job.name==shell_name ? chdir("/fs") : chdir(FOLDER);
}

/** Beside the desktop. The program gets no console and no input, only what
 * it opens itself. */
static int beside(void)
{
    uint8_t i;
    int rc;
    for (i=0; i<WINDOWS && started[i].slot; ++i) ;
    if (i==WINDOWS) return -KOS_EMFILE;
    rc=enter();
    if (rc) return rc;
    rc=job.app ? kos_start_extent(job.path,"",job.image.base,job.image.length,
                                  KOS_START_BACKGROUND,0,0,started+i)
               : kos_start(job.path,"",KOS_START_BACKGROUND,0,0,started+i);
    if (rc) started[i].slot=0;
    (void)chdir(job.cwd);
    return rc;
}

int launch(uint8_t n)
{
    int rc=0;
    const char *s;
    memset(&job,0,sizeof job);
    if (!n) {
        job.name=shell_name;
        (void)strlcpy(job.path,ZSHELL,sizeof job.path);
        return LAUNCH;
    }
    job.name=names[n-1];
    (void)strlcpy(job.path,FOLDER "/",sizeof job.path);
    (void)strlcpy(job.path+sizeof FOLDER,job.name,sizeof job.path-sizeof FOLDER);
    s=job.name+strlen(job.name)-3;
    job.app=(*s|32)=='a';
    if (job.app) rc=app_resolve(job.path,&job.image);
    if (!rc) {
        if (job.image.type!=APP_KVIEW && job.image.type!=APP_NULL) return LAUNCH;
        rc=beside();
    }
    if (rc) complain(rc);
    return 0;
}

void launch_run(void)
{
    uint16_t status=0;
    int rc=enter();
    if (!rc) {
        if (job.image.type==APP_EXCLUSIVE) kos_next_launch=KOS_START_EXCLUSIVE;
        rc=job.app ? kos_exec_extent(job.path,"",job.image.base,job.image.length,&status,0,0)
                   : kos_exec_options(job.path,"",&status,0);
        kos_next_launch=0;
        (void)chdir(job.cwd);
    }
    /* A program with windows but without a type asks to run beside. */
    if (!rc && status==KV_RESTART) {
        status=0;
        rc=beside();
    }
    if (rc) complain(rc);
    else if (status && job.name!=shell_name) {
        uint8_t i,n=strlcpy(alert,job.name,32);
        n+=strlcpy(alert+n," ended with code ",18);
        for (i=4; i--; status>>=4) alert[n+i]="0123456789ABCDEF"[status&15];
        alert[n+4]=0;
    }
}

void launch_collect(void)
{
    uint8_t i;
    uint16_t status;
    int rc;
    for (i=0; i<WINDOWS; ++i) {
        if (!started[i].slot) continue;
        rc=kos_wait(started+i,1,&status);
        if (rc!=-KOS_EAGAIN && rc!=-KOS_EHELD) started[i].slot=0;
    }
}
