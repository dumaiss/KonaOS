# Application files, directories and readers

## Opening files

This explains supported file access and its ownership/error model. Exact flags, records and error behavior belong to [filesystem ABI](../abi/kos/fs.h), [SDK file API](../user/sdk/include/kos/fs.h), [stdio](../user/sdk/include/klibc/stdio.h) and [reader API](../user/sdk/include/kos/reader.h). [VFS](vfs.md) owns kernel routing.

A application sees a file as a byte stream reached through the namespace. Its logical position and the number of bytes returned by a read are useful irrespective of how the provider obtains them. This is the central abstraction of the filesystem interface: the application is responsible for interpreting bytes, while the provider is responsible for locating them, tracking its cursor and reporting the actual progress of a transfer.

There are several levels of file access because applications have different needs. A small utility may use raw handles to transfer bounded blocks; a parser may benefit from a buffered stream; a music player may need a general reader that can refer to a file, memory or a resource inside a larger container. These are not independent filesystems. Each adds a policy above the same byte-oriented contracts.

## Recovery and external storage

`/system` is a flat read-only recovery namespace; `/fs` routes to IOC-FAT storage. `/dev` contains typed device objects rather than ordinary disk files. CWD and canonical paths are nucleus-managed; the provider owns its on-media objects/cursors. The roots are independent, with no overlay, mount-point or symlink mechanism that exposes an external file under `/system` or a recovery file under `/fs`. Thus `/system/shell.exe` and `/fs/shell.exe` name separate files; neither shadows the other.

The recovery provider and the external filesystem solve different system needs. Recovery files must remain accessible during boot, before the external filesystem is ready. ROMFS is consequently immutable and part of the ROM image. The nucleus can supply its FILE operations by resolving the validated recovery directory entry and copying the relevant physical ROM pages. It does not require the IOC transport to retrieve those bytes.

External storage instead lives behind a resident provider. IOC-FAT interprets FILE and FS requests in terms of controller filesystem operations; the IOC driver owns command/reply and bulk transport; the controller firmware owns the actual FAT filesystem and its media. The host Z80 does not implement FAT allocation and SD-sector management merely to read a file.

```mermaid
flowchart TB
    Interface["Raw FILE / FS interface"] --> VFS["VFS and handles"]
    VFS -->|/system| ROMFS["ROMFS cursor"]
    ROMFS --> Windows["DAT copy windows"]
    Windows --> ROM["ROM pages"]
    VFS -->|/fs| FAT["IOC-FAT provider"]
    FAT --> Cache["File, path and block cache"]
    Cache --> IOC["IOC transport"]
    IOC --> Controller["Controller FatFs"]
    Controller --> SD["SD card"]
```

A successful bind gives an application a cursor or namespace object, not the controller's own token. The external driver keeps those tokens and the associated file/directory state private. Device/media limitations can be stricter than the general naming and handle contracts. The provider, not the VFS router, is where such limits and their errors are implemented.

## Access layers

Raw SDK handles expose FILE/DIR protocol operations. Buffered stdio adds a process-local FILE pool. Readers adapt memory, handles, stdio or resources to seek/read/size callbacks. KRES adds named resource containers above files and can supply readers without changing VFS.

### Choosing raw handles, streams and readers

Raw file I/O is appropriate when the application already knows the transfer size and controls its buffer lifetime. Each operation sends one request and reports progress. Buffered stdio serves a different purpose: repeated small reads, character-level parsing or small writes can be aggregated into a 512-byte application-side buffer. That saves service crossings, but introduces a logical cursor distinct from the provider's current position. A reader provides another kind of abstraction: it presents callbacks over a backing object without requiring a decoder to know whether the object is a raw file, a stream, memory or a KRES resource.

```mermaid
flowchart LR
    Parser["Parser or player"] --> Reader["Reader"]
    Reader --> Backing["Borrowed backing: FILE, handle, KRES or memory"]
    Application["Application"] --> Stdio["Buffered stdio"]
    Stdio --> Handle["Raw FILE handle"]
    Application --> Handle
    Handle --> Call["CALL"]
```

A reader is not itself an open file. Copying its callback descriptor copies references, not the underlying cursor or ownership. This lets media and resource libraries share one I/O vocabulary without allocating a separate file context for every asset. It also requires the backing object to remain alive for every reader that uses it.

## Transfer semantics

Use the public declarations for `open/read/write/seek/close`, metadata, directories and namespace mutations. Return values distinguish negative errors, positive counts and zero EOF as specified by each call. A short read/write is observable progress, not implicit completion; a read-full helper loops only according to its callback contract.

StdIO accepts r/w/a byte-stream modes with optional b suffixes; update `+` modes are rejected by `fopen`, which returns `NULL` before opening a provider object. FILE objects own raw handles while open. `fread/fwrite` count whole items; partially transferred final items and buffered acceptance can affect bytes even when the whole-item count is smaller. A complete `fwrite` count does not prove a later flush succeeded.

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

Three additional operations belong to the internal nucleus–provider interface.
OPEN and ENUM pass their paths through the [fixed-core workspace](vfs.md#why-the-router-needs-fixed-workspace)
instead of a descriptor; CLOSE takes only the provider instance identity:

| op | number | frame | role |
|---|---|---|---|
| `KFS_OP_OPEN` | 13 | `payload[0..1]` path address, `payload[2..3]` flags; reply `payload[0]` = instance | the provider's `bind` |
| `KFS_OP_CLOSE` | 14 | `payload[0]` = instance | the provider's `unbind` |
| `KFS_OP_ENUM` | 15 | desc out: the caller's entries; `payload[0..1]` path, `payload[2..3]` cookie, `payload[4..5]` byte count | `ns_enum` below `/fs`; replies the next cookie |

### A complete read through the external provider

Consider a program displaying an image from `/fs/ART/FRAME.KIM`. The SDK resolves the open through the VFS. IOC-FAT opens the corresponding external object and retains the provider state, while the nucleus records the handle binding. Subsequent reads refer to that binding rather than repeating path traversal.

Suppose the viewer asks for a chunk to be placed in an active DATA zone. The SDK supplies the buffer and byte count to the CALL wrapper. The nucleus captures the current map and creates an OUT descriptor. IOC-FAT determines which file offsets and cached blocks correspond to the request. On a cache hit it can transfer bytes already retained in the canonical IOCFAT cache. On a miss it asks the IOC to issue a controller command and receive the admitted data through the bulk lane. The IOC's FatFs implementation obtains the requested file data from the card.

```mermaid
sequenceDiagram
    participant App as Application
    participant SDK as SDK
    participant Kernel as Nucleus
    participant FAT as IOC-FAT
    participant IOC as IOC
    App->>SDK: Read into caller buffer
    SDK->>Kernel: CALL with OUT buffer
    Kernel->>Kernel: Look up handle and capture caller map
    Kernel->>FAT: Dispatch read with OUT descriptor
    FAT->>FAT: Look up cached blocks
    alt Cache hit
        FAT->>FAT: Use retained bytes
    else Cache miss
        FAT->>IOC: Request controller command and data
        IOC-->>FAT: READY and admitted data
    end
    Note over Kernel,IOC: Transfer through descriptor copy or eligible borrow, as described below
    FAT-->>Kernel: Return result count
    Kernel->>Kernel: Restore caller mapping
    Kernel-->>SDK: Result count
    SDK-->>App: Bytes visible in original caller buffer
```

The transfer path depends on the actual buffer. Descriptor copies use the caller's captured physical page list and split at page boundaries. A suitable low-memory destination can instead be lent to the driver, avoiding an intermediate copy. A bulk cache hit can use the driver's bulk-copy facility. None of these changes the FILE contract: the caller receives the number of bytes transferred and the provider advances its cursor according to that progress.

This illustrates why both the file layer and the transport layer have separate caches and state. The IOC knows about the in-flight exchange, not the file's semantic position. IOC-FAT knows about file blocks, path records and media identity; it can decide whether an existing block is still usable. The VFS holds the binding and routes the call, but is not a second filesystem cache. A stdio buffer in the application is yet another layer, intended to coalesce the application's own small reads and writes.

### Directory traversal and media state

A directory listing is a sequence of bounded enumeration requests, not a requirement to allocate memory for the entire directory. The application retains a cookie or directory cursor and processes the entries as they arrive. The provider may retain path and enumeration information to avoid redundant controller work. Media identity is important: a cache entry or token associated with an earlier card state cannot safely name data on a subsequently mounted medium.

A new generation or stale state must therefore be treated differently from an ordinary cache miss. Provider state tied to the old medium cannot be assumed valid merely because the requested path or numerical token is unchanged. Applications should report the error and reopen or re-enumerate when appropriate rather than continue using an old file identity.

## Streams and borrowed readers

The stdio pool has four slots, each with a 512-byte buffer and logical cursor/error/EOF state. FILE pointers reference these library-owned reusable slots and become invalid after close/reuse.

Raw-handle adapters borrow a handle; stdio readers borrow a FILE; generic readers copy callback/context values without duplicating or closing the backing object.

Callers keep borrowed contexts, destination/source buffers and backing files alive until all readers/loaders/players forget them. Positive callback counts must not exceed the requested count and must fit the signed return representation.

There is no general stale-reference check. Stdio checks for a nonnull pointer and a nonzero handle, not a slot generation: a closed slot may be rejected while unused, but after reuse the same `FILE*` can operate on another stream. A reader retaining a closed handle, released backing storage or an expired context may report an error, access reassigned bytes or move an unrelated cursor. Keeping the reader descriptor alive does not keep its backing object alive.

## Read, seek, write and close

| Layer | Operation | Behavior |
|---|---|---|
| Raw handle | Bind/open | Acquires provider state and returns a process-owned handle. |
| Raw handle | Read/write | Sends one request per call; does not split an oversized buffer. Successful progress advances the provider cursor. |
| Stdio | Read/write, refill/push | Uses a 512-byte buffer and loops over bounded requests. Large reads can bypass the buffer using descriptor-sized chunks; logical position tracks bytes consumed or accepted. |
| Explicit helpers | Read-full and similar loops | Repeat bounded requests according to the helper's short-count and error contract. |
| Raw handle / stdio | Seek | Raw seek updates the provider cursor; stdio coordinates its logical position and buffer under the wrapper's rules. |
| Directory | Iterate | Retains iteration state (handle/cookie and mutable output record); provider enumeration may retain a directory cursor between batches. |
| Raw handle | Close | Unbinds the handle, requests provider cleanup where required, and releases the local row; provider cleanup status is not universally propagated. |
| Stdio | `fclose` | Attempts to flush, then closes the raw handle even if flushing fails. Clears the stream slot and returns the first flush error, or the close result if flushing succeeded. |

Buffered input refills 512-byte blocks; logical position advances as consumed. Buffered output accepts bytes before pushing them. An append stream seeks to end at open according to the implementation; it does not provide a concurrent append transaction. Child execution copies CWD but creates fresh standard console handles; it does not inherit parent FILE cursors.

### Two positions in a buffered stream

Imagine that a stream initially has a logical position of zero. Its first one-byte read may refill an entire 512-byte buffer from the underlying FILE handle. The provider can now be positioned after that block even though the application has consumed only its first byte. The remaining bytes are served locally. A seek, a change between input and output, or direct manipulation of the same raw handle can invalidate that relationship.

For this reason, a raw handle borrowed by a reader and a buffered FILE wrapping it are not independent access paths that can freely alternate on the same cursor. The owner of the backing object must coordinate their use. Independent positions require independent provider instances where the provider permits them.

Output buffering has a related but asymmetric consequence. The application can receive a successful count when bytes have entered the local buffer, before the provider sees any of them. The flush is the point at which the buffered data is transferred. An application saving an edited document must therefore check the final flush/close result, not merely the earlier write count.

## Cursor and span lifetime

Serialize library scratch and each shared file/reader cursor. Source/destination spans must be representable and remain mapped for the entire operation. A handle returned by one process cannot name an unrelated process's same numeric slot. `/system` remains immutable; cross-provider rename cannot be assumed.

## Partial writes and retry

Read/write/seek/metadata errors can follow partial effects. In particular, buffered output push retains its original full dirty buffer/count after a later failed write, even if a prefix already reached the provider: retry can resend the prefix. `fclose` clears its slot despite flush/close error. Console buffering has its own discard/short-result limitations.

IOCFAT seek adds an offset in 32-bit arithmetic without a general overflow guard; caller range restrictions matter. Readers do not manufacture independent cursors. Successful local cleanup does not prove storage durability, physical media health or acknowledged release.

### Transfer confirmation and persistence

At the IOC boundary, sending a bulk write is only one step of a larger operation. The provider must receive the matching successful completion before treating the transfer as confirmed. A cache cannot safely publish a write as successful simply because the transport sent all requested bytes. Conversely, a failure does not imply that no bytes reached the destination.

A confirmed write, an SDK stream flush and a durable update on physical media are distinct concepts. Each layer reports only the guarantee it implements. If a short write returned a positive count, an application can normally advance by that count according to the raw contract. But the retained-buffer failure described above is not equivalent to a raw short write: blindly retrying an entire dirty buffer after a partially successful push can repeat a prefix. For a save workflow, retain enough application state to diagnose or recover from a failure and avoid treating an unsuccessful close as proof that the old file is intact.

A different filesystem driver could satisfy the same FILE/FS contracts with its own cache, media and write-confirmation policy. Nothing in the application's ordinary open/read/write vocabulary requires the external provider to use FAT or IOC.

## Pool and request sizes

Descriptor requests are bounded at 4096 bytes; buffered stdio uses 512-byte blocks. These configured pools can exhaust independently:

| Resource | Capacity and scope | Source |
|---|---|---|
| Stdio streams | Four FILE slots per process, each with a 512-byte buffer; `fopen` returns `NULL` when all are occupied | [Stdio implementation](../user/sdk/src/stdio.c) |
| VFS handles | 24 rows system-wide, shared by all processes, including standard handles and suspended parents; handle numbers are process-local | [Process handles and CWD](vfs.md#process-handles-and-cwd) |
| IOC-FAT file instances | Four slots shared by clients of the provider (`IOCFAT_FILE_HANDLES`); exhaustion returns `EMFILE` | [IOC-FAT implementation](../drivers/iocfat/iocfat.c) |
| IOC-FAT directory instances | One provider slot (`IOCFAT_DIR_HANDLES`), used for internal traversal and enumeration, including a parked continuation; this is not a per-process directory allowance | [IOC-FAT implementation](../drivers/iocfat/iocfat.c) |

These are fixed pool capacities, not measured occupancy. Other providers have their own instance limits. Larger file offsets do not make a single target count or mapped memory span larger than its 16-bit representation.

IOC-FAT retains two shared 1 KiB read-ahead rings for four independent FILE instances. Current and other metadata track instance ownership independently of cached path identity; selection uses invalid rings first and then the less recently selected resident. Reads by a third or fourth active file can evict prefetched bytes. Closing a file releases its ring ownership. Writes, truncation, namespace changes and media resets invalidate affected content. Four open files therefore do not provide four persistent prefetch windows. Direct reads participate in residency selection.

The FS2 provider must advertise at least four FILE slots and one directory slot in a valid CAPS v1 reply. Insufficient or malformed capability replies leave `/fs` unavailable while recovery through `/system` remains usable.


## Implementation locator

[Raw FILE wrappers](../user/sdk/src/fs.c) · [StdIO pool/refill/push](../user/sdk/src/stdio.c) · [Buffered reads](../user/sdk/src/fread.c) · [Buffered writes](../user/sdk/src/fwrite.c) · [Seek](../user/sdk/src/fseek.c) · [Readers](../user/sdk/src/reader.c) · [Handle reader](../user/sdk/src/reader_handle.c) · [StdIO reader](../user/sdk/src/reader_stdio.c) · [IOCFAT provider](../drivers/iocfat/iocfat.c)

## Further reading

[SDK](sdk.md) · [VFS](vfs.md) · [KRES](kres-sdk.md) · [ROMFS](romfs-format.md) · [Audio reader lifetimes](snd-sdk.md)
