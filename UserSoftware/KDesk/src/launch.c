/** Starting programs, and collecting them. */
#include "desk.h"
#include "kos/app.h"
#include "kos/kres_konaos.h"

#define FOLDER "/fs/apps"
#define ZSHELL "/system/shell.exe"
#define BROWSER "/system/files.exe"
#define SETTINGS "/system/settings.exe"

char names[PROGRAMS][NAME_BYTES];
uint8_t programs;
char alert[64];
static const char shell_name[]="ZShell";

/** What will run, chosen while the desktop still has the screen. */
static struct {
    char path[KOS_PATH_MAX],cwd[KOS_PATH_MAX],args[KOS_STARTUP_TAIL_MAX+1];
    const char *name;
    uint8_t app,resolved;
    struct app_extent image;
} job;
struct started started[BESIDE+1];
uint8_t stopping;
char folder[KOS_PATH_MAX];
uint8_t folder_due,launch_due;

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
    char *slash=strrchr(job.path,'/');
    int rc=getcwd(job.cwd,sizeof job.cwd);
    if (rc<0) return rc;
    if (job.name==shell_name) return chdir("/fs") ? chdir("/system") : 0;
    *slash=0;
    rc=chdir(job.path);
    *slash='/';
    return rc;
}

/** Beside the desktop. The program gets no console and no input, only what
 * it opens itself. */
static int beside(void)
{
    uint8_t i;
    int rc;
    char *dot;
    struct started *s=started;
    for (i=0; i<BESIDE && s->name[0]; ++i) ++s;
    if (i==BESIDE) return -KOS_EMFILE;
    rc=enter();
    if (rc) return rc;
    rc=job.app ? kos_start_extent(job.path,job.args,job.image.base,job.image.length,
                                  KOS_START_BACKGROUND,0,0,&s->id)
               : kos_start(job.path,job.args,KOS_START_BACKGROUND,0,0,&s->id);
    if (!rc) {
        (void)strlcpy(s->name,job.name,sizeof s->name);
        dot=strrchr(s->name+1,'.');
        if (dot) *dot=0;
    }
    (void)chdir(job.cwd);
    return rc;
}

/** job.path is an EXE or an APP. */
int launch_go(void)
{
    int rc=0;
    const char *s;
    launch_due=0;
    job.name=strrchr(job.path,'/')+1;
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

int launch(uint8_t n)
{
    memset(&job,0,sizeof job);
    if (!n) {
        job.name=shell_name;
        (void)strlcpy(job.path,ZSHELL,sizeof job.path);
        return LAUNCH;
    }
    (void)strlcpy(job.path,FOLDER "/",sizeof job.path);
    (void)strlcpy(job.path+sizeof FOLDER,names[n-1],sizeof job.path-sizeof FOLDER);
    return launch_go();
}

uint8_t launch_settings(void)
{
    uint8_t k,w;
    int rc;
    for (k=0; k<BESIDE; ++k) {
        if (strcmp(started[k].name,"settings")) continue;
        for (w=0; w<WINDOWS; ++w)
            if (window[w].owner && !memcmp(&client[window[w].owner-1].id,&started[k].id,sizeof started->id))
                break;
        return w;
    }
    memset(&job,0,sizeof job);
    (void)strlcpy(job.path,SETTINGS,sizeof job.path);
    job.name=strrchr(job.path,'/')+1;
    rc=beside();
    if (rc) complain(rc);
    return WINDOWS;
}

uint8_t launch_request(uint16_t length)
{
    uint8_t *args;
    uint16_t n;
    if (launch_due) return KV_NO_ROOM;
    if (length<6 || length>sizeof job.path+sizeof job.args || block[length-1] ||
        block[0]!='/') return KV_BAD;
    n=strlen((char *)block)+1;
    args=block+n;
    if (n>sizeof job.path || n<6 || n==length || n+strlen((char *)args)+1!=length ||
        length-n>sizeof job.args || !strrchr((char *)block,'/')[1]) return KV_BAD;
    memset(&job,0,sizeof job);
    memcpy(job.path,block,n);
    memcpy(job.args,args,length-n);
    launch_due=1;
    return KV_OK;
}

void browser_start(void)
{
    uint16_t status;
    char *name=started[BESIDE].name;
    if (*name) {
        if (kos_alive(&browser)==1) return;
        (void)kos_wait(&browser,1,&status);
        *name=0;
    }
    if (!kos_start(BROWSER,"",KOS_START_BACKGROUND,0,0,&browser))
        (void)strlcpy(name,"Files",sizeof started->name);
}

void browser_open(uint8_t n)
{
    (void)strlcpy(folder,n ? "/system" : "/fs",sizeof folder);
    folder_due=1;
    work|=WORK_EVENTS;
    browser_start();
}

uint8_t launch_below(void)
{
    return job.name==shell_name;
}

int launch_text(struct kos_pid *id)
{
    int rc=enter();
    if (rc) return rc;
    rc=kos_start(job.path,job.args,KOS_START_FOREGROUND,0,0,id);
    (void)chdir(job.cwd);
    return rc;
}

void launch_ended(int rc)
{
    if (rc) complain(rc);
}

void launch_run(void)
{
    uint16_t status=0;
    int rc=enter();
    if (!rc) {
        if (job.image.type==APP_EXCLUSIVE) kos_next_launch=KOS_START_EXCLUSIVE;
        rc=job.app ? kos_exec_extent(job.path,job.args,job.image.base,job.image.length,&status,0,0)
                   : kos_exec_options(job.path,job.args,&status,0);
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
    for (i=0; i<=BESIDE; ++i) {
        if (!started[i].name[0]) continue;
        rc=kos_wait(&started[i].id,1,&status);
        if (rc!=-KOS_EAGAIN && rc!=-KOS_EHELD) started[i].name[0]=0;
    }
}

/** Its windows go when the desktop learns of the end. */
void launch_stop(void)
{
    struct started *s=started+stopping-1;
    int rc;
    stopping=0;
    rc=kos_kill(&s->id);
    if (!rc || rc==-KOS_ESTALE) return;
    job.name=s->name;
    complain(rc);
}
