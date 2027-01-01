/**
 * fs.h: SDK implementation/contracts. Public declarations own
 * caller-facing behavior; definitions document local state and ordering.
 */

#ifndef KOS_SDK_FS_H
#define KOS_SDK_FS_H

#include "kos/types.h"
#include "kos/fs.h"
#include "kos/object.h"

/**
 * Bind path with supplied FILE flags and check resolved type. Return owned
 * handle, negative bind error or EINVAL after attempted unbind of a wrong
 * type; cleanup status ignored. Release with close or process teardown.
 */
int open(const char *path, unsigned char flags);
/**
 * Reject handle below first ordinary bound number; otherwise narrow to8bits
 * and unbind. Return unbind result; require a real process-owned FILE handle.
 * It does not call sync explicitly.
 */
int close(unsigned int handle);
/**
 * Read 1..4096 bytes into the caller's buffer. The entire span must be
 * within 0100h..DFFFh or the call fails with -KOS_EINVAL before transfer.
 * The handle narrows to eight bits. FILE requests use at most 512 bytes
 * each, so peers can run between requests. Keep the buffer, mapping and
 * handle valid until return. Stop at a short count, EOF or error. Return
 * bytes read, zero at initial EOF, or a negative initial error.
 */
int read(unsigned int handle, void *buffer, unsigned int length);
/**
 * Write 1..4096 bytes with the same span, handle and lifetime rules as
 * read(). FILE requests use at most 512 bytes each. Return progress up to
 * the first short count or error, or a negative error if none succeeded.
 * Completed writes remain visible. The entire operation is not atomic.
 */
int write(unsigned int handle, const void *buffer, unsigned int length);

/**
 * Send FILE SEEK with a five-byte IN record (origin, then the signed 32-bit
 * offset). Return a negative error, else the new position from the reply
 * words; positions above LONG_MAX have negative representation. Handle
 * narrows to 8 bits; provider validates origin/range.
 */
long seek(unsigned int handle, long offset, unsigned char whence);
/**
 * Send descriptor-free FILE SYNC and return provider result. It does not flush
 * FILE* buffers; call fflush for buffered streams.
 */
int sync(unsigned int handle);
/**
 * Send FILE TRUNCATE with the unsigned 32-bit new length in DE (low) and HL
 * (high), no buffer.
 * Return provider status; file position/contents effects and read-only refusal
 * belong to provider. Handle narrows8bits.
 */
int  truncate(unsigned int handle, unsigned long length);

/**
 * Validate nonnull out and the path, then ask the nucleus (SYS_NS_OP STAT)
 * for the packed metadata, which it writes to out only on success. Return 0
 * or a negative error. The path may be absolute or CWD-relative.
 */
int stat(const char *path, struct kfs_stat *out);
/**
 * Validate the nonempty path and run the name operation through the
 * nucleus (SYS_NS_OP), which resolves the path and asks its provider.
 * Return 0 or a negative error. The path is borrowed for the call and may be
 * absolute or CWD-relative.
 */
int mkdir(const char *path);
/**
 * Validate the nonempty path and run the name operation through the
 * nucleus (SYS_NS_OP), which resolves the path and asks its provider.
 * Return 0 or a negative error. The path is borrowed for the call and may be
 * absolute or CWD-relative.
 */
int rmdir(const char *path);
/**
 * Validate the nonempty path and run the name operation through the
 * nucleus (SYS_NS_OP), which resolves the path and asks its provider.
 * Return 0 or a negative error. The path is borrowed for the call and may be
 * absolute or CWD-relative. On success, handles open on that file answer
 * ESTALE until closed; other open files are unaffected.
 */
int unlink(const char *path);
/**
 * Validate both paths and run SYS_NS_OP RENAME. Return 0 or a negative
 * error; destination routing and cross-provider refusal are nucleus policy.
 * Uses the shared syscall scratch, so calls are serialized. On success,
 * handles open on the renamed file answer ESTALE until closed; other open
 * files are unaffected.
 */
int rename(const char *oldpath, const char *newpath);

#endif /* KOS_SDK_FS_H */
