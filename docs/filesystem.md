# Application files, directories and readers

## Opening files

This explains supported file access and its ownership/error model. Exact flags, records and error behavior belong to [filesystem ABI](../abi/kos/fs.h), [SDK file API](../user/sdk/include/kos/fs.h), [stdio](../user/sdk/include/klibc/stdio.h) and [reader API](../user/sdk/include/kos/reader.h). [VFS](vfs.md) owns kernel routing.

## Recovery and external storage

`/system` is a flat read-only recovery namespace; `/fs` routes to IOC-FAT storage. `/dev` contains typed device objects rather than ordinary disk files. CWD and canonical paths are nucleus-managed; the provider owns its on-media objects/cursors.

## Access layers

Raw SDK handles expose FILE/DIR protocol operations. Buffered stdio adds a process-local FILE pool. Readers adapt memory, handles, stdio or resources to seek/read/size callbacks. KRES adds named resource containers above files and can supply readers without changing VFS.

## Transfer semantics

Use the public declarations for `open/read/write/seek/close`, metadata, directories and namespace mutations. Return values distinguish negative errors, positive counts and zero EOF as specified by each call. A short read/write is observable progress, not implicit completion; a read-full helper loops only according to its callback contract.

StdIO accepts r/w/a byte-stream modes with optional b suffixes; update `+` modes are not supported. FILE objects own raw handles while open. `fread/fwrite` count whole items; partially transferred final items and buffered acceptance can affect bytes even when the whole-item count is smaller. A complete `fwrite` count does not prove a later flush succeeded.

### The FILE protocol (type `FILE`)

On a bound file. `payload[0]` of every operation is the instance identity,
which the nucleus stamps from the handle, so a driver finds its per-file
state without a table of handles.

| op | number | frame | result |
|---|---|---|---|
| `KFILE_OP_READ` | 0 | desc out, offset, length | bytes read (0 at end of file); advances the position |
| `KFILE_OP_WRITE` | 1 | desc in, offset, length | bytes written; `KOS_EROFS` on a read-only provider |
| `KFILE_OP_SEEK` | 2 | `arg0` = origin, `payload[1..4]` = signed 32-bit offset | 0; the reply's `payload[1..4]` is the new position |
| `KFILE_OP_META` | 3 | — | 0; the reply payload is a `struct kfs_stat` |
| `KFILE_OP_SYNC` | 4 | — | 0 after the flush |
| `KFILE_OP_TRUNCATE` | 6 | `payload[1..4]` = the new length, little-endian unsigned 32-bit | 0; a length at or past the size is a no-op, a shorter one shrinks the file, drops the driver's cached blocks and clamps a position past the new end to it. `KOS_EROFS` on a read-only provider |

### The filesystem-namespace protocol (type `FS`)

`bind("/fs", 0)` or `bind("/system", 0)` returns a namespace handle for name
operations. The path below the root (`/GAMES` for `/fs/GAMES`) goes in the
descriptor. The numbers start at 8 so one dispatch can serve both
protocols.

| op | number | descriptor | result |
|---|---|---|---|
| `KFS_OP_MKDIR` | 8 | in: the path | 0 |
| `KFS_OP_RMDIR` | 9 | in: the path (must be empty) | 0 |
| `KFS_OP_UNLINK` | 10 | in: the file | 0 |
| `KFS_OP_RENAME` | 11 | in: the source path, NUL, the target path | 0 |
| `KFS_OP_STAT` | 12 | in: the path | 0; the reply payload is a `struct kfs_stat` |

Between the nucleus `/fs` provider and the driver, three more operations
carry the path through the fixed-core workspace instead of a descriptor:

| op | number | frame | role |
|---|---|---|---|
| `KFS_OP_OPEN` | 13 | `payload[0..1]` path address, `payload[2..3]` flags; reply `payload[0]` = instance | the provider's `bind` |
| `KFS_OP_CLOSE` | 14 | `payload[0]` = instance | the provider's `unbind` |
| `KFS_OP_ENUM` | 15 | desc out: the caller's entries; `payload[0..1]` path, `payload[2..3]` cookie, `payload[4..5]` byte count | `ns_enum` below `/fs`; replies the next cookie |

## Streams and borrowed readers

The stdio pool has four slots, each with a 512-byte buffer and logical cursor/error/EOF state. FILE pointers reference these library-owned reusable slots and become invalid after close/reuse. Raw-handle adapters borrow a handle; stdio readers borrow a FILE; generic readers copy callback/context values without duplicating or closing the backing object.

Callers keep borrowed contexts, destination/source buffers and backing files alive until all readers/loaders/players forget them. Positive callback counts must not exceed the requested count and must fit the signed return representation.

## Read, seek, write and close

Bind/open acquires provider state. Each raw SDK read/write issues one request and does not split an oversized buffer; stdio and explicit helpers loop over bounded requests. Successful progress advances the relevant cursor. Seek updates logical/provider positions under each wrapper's rules. Directory iteration uses its own owned handle/cookie and mutable output record. Close attempts flush/provider release then discards local state as specified, even when an error occurs.

Buffered input refills 512-byte blocks; logical position advances as consumed. Buffered output accepts bytes before pushing them. An append stream seeks to end at open according to the implementation; it does not provide a concurrent append transaction. Child execution copies CWD but creates fresh standard console handles; it does not inherit parent FILE cursors.

## Cursor and span lifetime

Serialize library scratch and each shared file/reader cursor. Source/destination spans must be representable and remain mapped for the entire operation. A handle returned by one process cannot name an unrelated process's same numeric slot. `/system` remains immutable; cross-provider rename cannot be assumed.

## Partial writes and retry

Read/write/seek/metadata errors can follow partial effects. In particular, buffered output push retains its original full dirty buffer/count after a later failed write, even if a prefix already reached the provider: retry can resend the prefix. `fclose` clears its slot despite flush/close error. Console buffering has its own discard/short-result limitations.

IOCFAT seek adds an offset in 32-bit arithmetic without a general overflow guard; caller range restrictions matter. Readers do not manufacture independent cursors. Successful local cleanup does not prove storage durability, physical media health or acknowledged release.

## Pool and request sizes

Descriptor requests are bounded at 4096 bytes; buffered stdio uses 512-byte blocks. Four FILE slots, provider FILE/DIR tables and process handles can exhaust independently. Larger file offsets do not make a single target count or mapped memory span larger than its 16-bit representation.

## Implementation locator

[Raw FILE wrappers](../user/sdk/src/fs.c) · [StdIO pool/refill/push](../user/sdk/src/stdio.c) · [Buffered reads](../user/sdk/src/fread.c) · [Buffered writes](../user/sdk/src/fwrite.c) · [Seek](../user/sdk/src/fseek.c) · [Readers](../user/sdk/src/reader.c) · [Handle reader](../user/sdk/src/reader_handle.c) · [StdIO reader](../user/sdk/src/reader_stdio.c) · [IOCFAT provider](../drivers/iocfat/iocfat.c)

## Further reading

[SDK](sdk.md) · [VFS](vfs.md) · [KRES](kres-sdk.md) · [ROMFS](romfs-format.md) · [Audio reader lifetimes](snd-sdk.md)
