/** Starting programs, and collecting them. */
#include "desk.h"

#define FOLDER "/fs/apps"
#define SHELL "/system/shell.exe"
#define BROWSER "/system/files.exe"
#define SETTINGS "/system/settings.exe"

char names[PROGRAMS][NAME_BYTES];
uint8_t programs;
char alert[64];
static const char shell_name[]="Shell";
char text_name[16];

/** What will run, chosen while the desktop still has the screen. */
static struct {
    char path[KOS_PATH_MAX],cwd[KOS_PATH_MAX],args[KOS_STARTUP_TAIL_MAX+1];
    const char *name;
    struct kv_start_as as;
} job;
struct started started[BESIDE+1];
uint8_t stopping;
char folder[KOS_PATH_MAX];
uint8_t folder_due,launch_due;

void launch_scan(void)
{
    static struct kos_ns_entry e;
    static const char ends[]="appexettp";
    unsigned int cookie=0;
    const char *s;
    uint8_t n,i;
    programs=0;
    while (programs<PROGRAMS && list(FOLDER,&cookie,&e,1)>0) {
        n=e.name_length;
        if ((e.flags & KOS_NS_ENTRY_CONTAINER) || n<6) continue;
        s=&e.name[n-5];
        if (s[0]!='.') continue;
        for (i=0; i<9; i+=3)
            if ((s[1]|32)==ends[i] && (s[2]|32)==ends[i+1] && (s[3]|32)==ends[i+2]) break;
        if (i==9) continue;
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

static int begin(uint8_t flags, struct kos_pid *id)
{
    return job.as.length ? kos_start_extent(job.path,job.args,job.as.base,job.as.length,flags,0,0,id)
                         : kos_start(job.path,job.args,flags,0,0,id);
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
    rc=begin(KOS_START_BACKGROUND,&s->id);
    if (!rc) {
        (void)strlcpy(s->name,job.name,sizeof s->name);
        dot=strrchr(s->name+1,'.');
        if (dot) *dot=0;
        if (job.as.how!=KV_AS_HIDDEN) launch_wait(i+1);
    }
    (void)chdir(job.cwd);
    return rc;
}

/** Start what the browser has looked at. */
int launch_go(void)
{
    int rc;
    launch_due=starting=0;
    job.name=strrchr(job.path,'/')+1;
    if (job.as.how!=KV_AS_BESIDE && job.as.how!=KV_AS_HIDDEN) return LAUNCH;
    rc=beside();
    if (rc) complain(rc);
    return 0;
}

/** The browser looks into the file and answers with a request. */
static void ask(void)
{
    (void)strlcpy(folder,job.path,sizeof folder);
    folder_due=2+(job.args[0]!=0);
    work|=WORK_EVENTS;
    browser_start();
    launch_wait(BESIDE+1);
}

int launch(uint8_t n)
{
    memset(&job,0,sizeof job);
    if (!n) {
        job.name=shell_name;
        job.as.how=KV_AS_COMMAND;
        (void)strlcpy(job.path,SHELL,sizeof job.path);
        return LAUNCH;
    }
    (void)strlcpy(job.path,FOLDER "/",sizeof job.path);
    (void)strlcpy(job.path+sizeof FOLDER,names[n-1],sizeof job.path-sizeof FOLDER);
    ask();
    return 0;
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
    uint16_t n,all;
    uint8_t answer=0;
    if (launch_due) return KV_NO_ROOM;
    if (length<6 || length>sizeof job.path+sizeof job.args || block[0]!='/') return KV_BAD;
    block[length]=0;
    n=strlen((char *)block)+1;
    args=block+n;
    all=n+strlen((char *)args)+1;
    if (n>sizeof job.path || n<6 || all-n>sizeof job.args || !strrchr((char *)block,'/')[1] ||
        (all!=length && all+sizeof job.as!=length)) return KV_BAD;
    if (all!=length) {
        answer=block[all] & KV_AS_ANSWER;
        block[all]&=~KV_AS_ANSWER;
        if (block[all]>KV_AS_HIDDEN) return KV_BAD;
    }
    /* The arguments of the question stay there. */
    if (!answer || *args || strcmp(job.path,(char *)block)) memcpy(job.args,args,all-n);
    memcpy(job.path,block,n);
    if (all==length) ask();
    else {
        memcpy(&job.as,block+all,sizeof job.as);
        launch_due=1;
    }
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

/** A command runs in the shell, in the folder of the program, if there is room
 * for its name. */
static uint8_t in_shell;
uint8_t launch_below(void)
{
    uint8_t n;
    char *dot;
    if (job.as.how!=KV_AS_SCREEN && job.as.how!=KV_AS_COMMAND) return 0;
    (void)strlcpy(text_name,job.name,sizeof text_name);
    dot=strrchr(text_name+1,'.');
    if (dot) *dot=0;
    n=strlen(job.name)+3u+strlen(job.args);
    in_shell=job.as.how==KV_AS_COMMAND && job.name!=shell_name && n<=KOS_STARTUP_TAIL_MAX;
    if (in_shell) (void)strlcpy(text_name,shell_name,sizeof text_name);
    return 1;
}

int launch_text(struct kos_pid *id)
{
    static char line[KOS_STARTUP_TAIL_MAX+1];
    int rc=enter();
    if (rc) return rc;
    launch_since();
    if (!in_shell) rc=begin(KOS_START_FOREGROUND,id);
    else {
        (void)strlcpy(line,"./",sizeof line);
        (void)strlcat(line,job.name,sizeof line);
        (void)strlcat(line," ",sizeof line);
        (void)strlcat(line,job.args,sizeof line);
        rc=kos_start(SHELL,line,KOS_START_FOREGROUND,0,0,id);
    }
    (void)chdir(job.cwd);
    return rc;
}

void launch_ended(int rc, uint16_t status)
{
    if (rc) complain(rc);
    else if (status && status!=KOS_STATUS_KILLED && strcmp(text_name,shell_name)) {
        uint8_t i,n=strlcpy(alert,job.name,32);
        n+=strlcpy(alert+n," ended with code ",18);
        for (i=4; i--; status>>=4) alert[n+i]="0123456789ABCDEF"[status&15];
        alert[n+4]=0;
    }
}

void launch_run(void)
{
    uint16_t status=0;
    int rc=enter();
    text_name[0]=0;
    if (!rc) {
        if (job.as.how==KV_AS_ALONE) kos_next_launch=KOS_START_EXCLUSIVE;
        rc=job.as.length ? kos_exec_extent(job.path,job.args,job.as.base,job.as.length,&status,0,0)
                         : kos_exec_options(job.path,job.args,&status,0);
        kos_next_launch=0;
        (void)chdir(job.cwd);
    }
    /* A program with windows from an older SDK asks to run beside. */
    if (!rc && status==KV_RESTART) {
        status=0;
        rc=beside();
    }
    launch_ended(rc,status);
}

void launch_collect(void)
{
    uint8_t i;
    uint16_t status;
    int rc;
    for (i=0; i<=BESIDE; ++i) {
        if (!started[i].name[0]) continue;
        rc=kos_wait(&started[i].id,1,&status);
        if (rc!=-KOS_EAGAIN && rc!=-KOS_EHELD) {
            started[i].name[0]=0;
            if (starting==i+1) launch_arrived();
        }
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
