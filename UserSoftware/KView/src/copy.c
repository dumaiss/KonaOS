/** Each transfer turn borrows resident paths and bytes for one raw call. */
#include "files.h"

struct file_copy copy;

/** Begin with no owned descriptors or reported destination. */
void copy_begin(void)
{
    memset(&copy,0,sizeof copy);
    copy.source=copy.target=-1;
    copy.stage=SOURCE_PRECHECK;
}

/** Release one owed handle, preserving any earlier outcome. */
void copy_release(int *handle)
{
    int rc;
    if (*handle<0) return;
    rc=close(*handle);
    *handle=-1;
    if (!copy.status) copy.status=rc;
}

/** Abort the workflow without replaying or deleting any on-media bytes. */
void copy_abort(int status)
{
    if (!copy.stage) return;
    if (!copy.status) copy.status=status;
    copy_release(&copy.target);
    copy_release(&copy.source);
    copy.stage=0;
}

/** Check an exact raw transfer, including zero at a known end. */
int copy_exact(int rc, int expected)
{
    return rc<0 ? rc : (rc==expected ? 0 : COPY_SHORT);
}

/** Bound a transfer by the bytes remaining in the known extent. */
unsigned int copy_chunk(unsigned int cap)
{
    return copy.left<cap ? (unsigned int)copy.left : cap;
}

/** Seek to zero without narrowing a possibly nonzero returned offset. */
int copy_rewind(int handle)
{
    long position=seek(handle,0,KFS_SEEK_SET);
    if (!position) return 0;
    return position<0 && position>=-255 ? (int)position : -KOS_EIO;
}

