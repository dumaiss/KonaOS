/** Perform one foreground provider call with only resident state and buffers. */
#include "files.h"

/** One call per turn lets the foreground test cancellation between calls.
 * Owning a descriptor means only that its local release is owed. */
int copy_turn(void)
{
    int rc=0;
    unsigned int n;
    long length;
    switch (copy.stage) {
    case SOURCE_PRECHECK:
    case SOURCE_STAT: {
        struct kfs_stat st;
        rc=stat(job.request,&st);
        if (!rc && st.type!=KFS_TYPE_FILE) rc=-KOS_EISDIR;
        if (!rc && st.size>0x7FFFFFFFUL) rc=-KOS_EINVAL;
        break;
    }
    case SOURCE_OPEN:
        copy.source=open(job.request,KFS_O_READ);
        if (copy.source<0) rc=copy.source;
        break;
    case SOURCE_LENGTH:
        length=seek(copy.source,0,KFS_SEEK_END);
        if (length<0) rc=length>=-255 ? (int)length : -KOS_EINVAL;
        else copy.left=copy.length=length;
        break;
    case SOURCE_REWIND:
    case CHECK_SOURCE_REWIND:
        rc=copy_rewind(copy.source);
        break;
    case TARGET_CREATE:
        copy.may_exist=1;
        copy.target=open(job.cwd,KFS_O_WRITE|KFS_O_CREATE|KFS_O_EXCL);
        if (copy.target<0) {
            rc=copy.target;
            if (rc==-KOS_EEXIST || rc==-KOS_EROFS) copy.may_exist=0;
        }
        if (!copy.length) copy.stage=DATA_WRITE;
        break;
    case DATA_READ:
        n=copy_chunk(512);
        rc=copy_exact(read(copy.source,file_bytes,n),n);
        break;
    case DATA_WRITE:
        n=copy_chunk(512);
        rc=copy_exact(write(copy.target,file_bytes,n),n);
        if (!rc) {
            copy.left-=n;
            if (copy.left) copy.stage=DATA_READ-1;
        }
        break;
    case SOURCE_END:
    case CHECK_SOURCE_END:
        rc=copy_exact(read(copy.source,file_bytes,1),0);
        break;
    case TARGET_SYNC:
        rc=sync(copy.target);
        break;
    case TARGET_CLOSE:
    case FINISH_TARGET:
        copy_release(&copy.target);
        rc=copy.status;
        break;
    case CHECK_OPEN:
        copy.verifying=1;
        copy.left=copy.length;
        copy.target=open(job.cwd,KFS_O_READ);
        if (copy.target<0) rc=copy.target;
        break;
    case CHECK_LENGTH:
        length=seek(copy.target,0,KFS_SEEK_END);
        if (length<0) rc=length>=-255 ? (int)length : -KOS_EINVAL;
        else if ((unsigned long)length!=copy.length) rc=COPY_MISMATCH;
        break;
    case CHECK_TARGET_REWIND:
        rc=copy_rewind(copy.target);
        if (!copy.length) copy.stage=CHECK_TARGET;
        break;
    case CHECK_SOURCE:
        n=copy_chunk(256);
        rc=copy_exact(read(copy.source,file_bytes,n),n);
        break;
    case CHECK_TARGET:
        n=copy_chunk(256);
        rc=copy_exact(read(copy.target,file_bytes+256,n),n);
        if (!rc && memcmp(file_bytes,file_bytes+256,n)) rc=COPY_MISMATCH;
        if (!rc) {
            copy.left-=n;
            if (copy.left) copy.stage=CHECK_SOURCE-1;
        }
        break;
    case CHECK_TARGET_END:
        rc=copy_exact(read(copy.target,file_bytes,1),0);
        break;
    case FINISH_SOURCE:
        copy_abort(0);
        return 1;
    }
    if (rc) {
        copy_abort(rc);
        return 1;
    }
    ++copy.stage;
    return 0;
}
