# Namespace, handles and providers

## The namespace

An application should not have to know whether the bytes it wants reside in the recovery ROM or on the SD card, nor which physical device implements its console. KonaOS provides a single naming and binding mechanism for these otherwise unrelated resources. The namespace gives the application a way to find a provider; the protocol and the channel handle give it a way to continue working with the object after that initial lookup.

This is deliberately not a promise that every name denotes a conventional file. A keyboard, a console and a file can all be bound by name, but the operations accepted by those objects differ. The type returned by BIND is part of the contract. An application must not send file commands to a device merely because it obtained the device through the same namespace.

The nucleus manages naming, process ownership and routing. It leaves file allocation, device state, directory interpretation and operation-specific semantics to the relevant provider. This separation keeps the namespace independent of the physical storage or peripheral configuration.

## Root routes

Names route through three roots: `/dev` for typed publications, `/system` for immutable recovery FILE objects, and `/fs` for the installed filesystem provider. Root/grouping enumeration does not necessarily produce a bindable object. Relative names resolve against process CWD before routing.

The root is a logical construction of the nucleus, not the root directory of the SD card. In particular, a working external filesystem is not a prerequisite for the system namespace to exist.

```mermaid
flowchart LR
    Root["/"] --> System["/system<br/>Nucleus ROMFS provider"]
    System --> Recovery["Immutable recovery entries"]
    Root --> FS["/fs<br/>External filesystem provider"]
    FS --> Files["IOC-FAT files and directories"]
    Root --> Dev["/dev<br/>Publication registry"]
    Dev --> Endpoints["Typed driver endpoints"]
    Dev --> Input["input/"]
    Dev --> Serial["serial/"]
    Dev --> Video["video"]
    Dev --> Other["Other publications"]
```

The routing decision consumes the provider prefix. A path below `/fs` is interpreted according to the selected filesystem provider; a device path identifies a publication; a recovery path identifies an entry in the ROM store. The namespace's grouping nodes can be enumerated without pretending that each grouping has an open file cursor. This lets software discover a machine's configured devices and storage roots using the same basic name operations.

## Provider responsibilities

The router selects a provider from the path's root. Device publications associate names with typed endpoints, while grouping nodes make those names discoverable. `/system` files are served by the ROMFS FILE endpoint, an ordinary provider in the loader CODE group whose open records live in that group's DATA. The external filesystem provider owns its own open files and directories. For files the router sends `KFS_OP_OPEN` and records the returned object id in a channel row. Device leaves supply the endpoint and object from their publication record.

The channel table connects each handle to an owner, an endpoint and an object. After bind, the fixed channel dispatcher takes calls from `RST 20h` to the endpoint without entering the VFS. The nucleus also keeps each process's CWD, so relative names can be resolved before entering a provider. The sections below follow these bindings from creation to release and explain why routing uses fixed scratch memory across mapped-code calls.

## Paths and bindings

`bind` returns an opaque process-owned channel handle plus the actual protocol type. A handle is not a physical page, provider object id or endpoint index. The caller then calls the channel directly with `RST 20h`; the operation and its results are the protocol's register form, described with each operation in [protocol.h](../abi/kos/protocol.h). UNBIND releases the channel; ignored provider cleanup does not make release atomic.

A channel call takes `A` = handle, `B` = operation, `DE`/`HL` = arguments and, for an operation with a buffer, `IX` = the buffer and `IY` = its buffer word (length in bits 0–12, at most 4096; direction in bits 14–15: 1 IN, 2 OUT, 3 INOUT). It returns the provider's `HL`, `DE` and `BC`, or carry set with `A` = errno. The core accepts the call only when the handle's row is in range, its tag equals the handle and its owner is the running process; anything else is `EINVAL` before any provider code runs. The endpoint then runs with its own CODE pair and DATA mapped, sees the caller's process id in `A` and its own object id in `C`, and reaches the buffer only through the request token in `IX`. The core's contract and its tables are in [the channel-call core](../kernel/ipc/ipc_call.asm).

Paths contain 1–127 non-NUL bytes. Canonicalization handles separators, relative CWD and dot components under [path implementation](../kernel/vfs/path.c). The [enumeration contract](#enumerating-a-namespace) describes the caller-owned cookie and output array. [Protocol definitions](../abi/kos/protocol.h) own provider operations.

### Names and instances have different lifetimes

Resolving a path answers the question "which object or provider does this name refer to now?" A binding establishes an instance with a lifetime: a file cursor, a device claim or another provider-specific object. Once the binding exists, the application uses a local handle to refer to that instance. In a file read there is no reason to normalize the original path again; the provider already knows the file associated with its cursor.

```mermaid
flowchart TB
    Path["/fs/ART/FRAME.KIM"] --> Name["Canonical name"]
    Name --> Route["Root route"]
    Route --> Open["Provider OPEN"]
    Open --> Instance["Provider instance identity"]
    Instance --> Handle["Channel row<br/>Tag, owner, endpoint and exclusive flag, object"]
    Handle --> Read["RST 20h READ checks this row"]
```

Path lookup and provider OPEN happen once per bind. Each later READ checks the existing channel row and enters the endpoint without repeating that prefix.

These identities must not be collapsed into one integer. An endpoint identifies executable dispatch code, an object identifies its provider-side instance, and a handle identifies a process's binding. The same endpoint can implement many objects. Several channels can name the same (endpoint, object), for example a child's standard output and its parent's. Unbinding releases the local relationship and, when it removes the last channel naming that object, requests provider cleanup.

A namespace operation such as STAT or RENAME, by contrast, operates on a name. It does not require the caller to hold an open FILE object for that name. This distinction is why there are both FILE and FS protocols rather than one collection of operations all taking a file cursor.

### Namespace operations

`NS_OP` (syscall 13h) runs one name operation: `KFS_OP_MKDIR`, `RMDIR`, `UNLINK`, `RENAME` or `STAT`. Its ten-byte argument block, `struct kos_ns_op_args` in the [object ABI](../abi/kos/object.h), lives in the low window like NS_ENUM's and names the path by address and length; RENAME adds the new name and STAT adds the address of a 16-byte `struct kfs_stat`. Both names are normalized against the CWD before routing.

| Name | MKDIR, RMDIR, UNLINK, RENAME | STAT |
|---|---|---|
| below `/system` | `EROFS` | answered from the ROMFS entry |
| below `/fs` | forwarded to the filesystem endpoint | forwarded |
| below `/dev` | `ENOTSUP` | `ENOTSUP` |
| `/` | `ENOENT` | a directory record |

A RENAME from `/fs` to a name outside `/fs` is `EXDEV` before any provider runs. STAT writes its record only on success; the other operations return provider status. Without a filesystem endpoint, `/fs` names are `ENODEV`. Changing the CWD to `/fs` also requires the provider to confirm readable media with STAT on its root. The routing is `vfs_ns_op` in the [router](../kernel/vfs/router.c).

## Process handles and CWD

Each process owns **16 channel rows** (`IPC_CH_ROWS` in [the channel-call layout](../kernel/ipc/ipc_layout.h)). Each row holds a tag, an owner, an endpoint with the exclusive flag and an object. The tag combines a generation from 1 to 7 in bits 5–7 with a row number from 0 to 15. Values below 20h never identify channels. Bind searches from the local allocation cursor and advances the chosen row's generation. A free row has owner FFh and keeps its tag. Equal tags in different processes resolve independently.

With two standard channels, 14 local rows remain for other binds. BIND reports `EMFILE` when that process runs out. Suspended parents keep their own rows. A separate 8 KiB page provides a 16-bit word for every combination of 16 endpoints and 256 object numbers. Its low bits count live rows including loans, up to 512. Bit 15 records an exclusive holder. Binding and release update this word directly. Ordinary calls resolve the local row without updating the count. The mouse claim compares both the process and the tag.

The standard channels are created at launch and reported in the startup block (`KOS_STARTUP_STDOUT` and `KOS_STARTUP_STDIN` in [process.h](../abi/kos/process.h)); a zero byte means the channel is absent. The kernel's first process gets rows naming the `/console` publication's endpoint and object. Each child gets independent ordinary rows for its parent's live standard objects. Unbinding a standard row clears both the current startup slot and its inheritance reference. A closed slot stays absent in descendants even if another binding reuses the same tag. Applications must discard their own saved handles on close because generations repeat. Standard rows do not acquire the device. If the publication is missing or the pool fills, startup continues with absent standard channels.

VFS indexes 32 namespace slices by [process slot](../kernel/include/process.h). Each contains a 128-byte CWD and 128-byte origin. An empty CWD marks an unused row. The kernel and absent slots resolve against root. Ordinary child launch copies the directory. [Channel startup](../kernel/vfs/handles.c) separately chooses absent, foreground or explicitly redirected standard handles.

### Resolving a relative name

A shell with CWD `/fs/SONGS` can open `../ART/FRAME.KIM`. Normalization produces `/fs/ART/FRAME.KIM`. The first component chooses the filesystem provider, which receives the suffix and returns its own identity for the open file. The router records that identity in a channel row. Subsequent reads use the row without traversing the path again. Unbinding the handle releases that binding. A second open can have a different cursor even when it resolves to the same path.

### Enumerating a namespace

Root and device-group enumeration synthesize entries from registered providers and publications. A displayed grouping need not be bindable or support the operations of a leaf. `NS_ENUM` uses the [object ABI](../abi/kos/object.h): a caller-owned 16-bit cookie and an output array of 28-byte namespace records. The output buffer must hold at least one complete record.

1. Set the cookie to zero to start enumerating a path.
2. On success, consume exactly the returned count of records (`HL`, also written to the argument block's `count`). Keep the returned cookie and use the same path on the next call.
3. Continue after any positive count, even if the array was only partly filled. A short batch alone does not mean completion. A successful zero count ends this enumeration attempt.
4. On a carry-set error, stop consuming output. The syscall leaves the argument block's cookie and count unchanged, but the output buffer may already contain partial writes. Those old fields do not describe a successful batch. To begin a fresh attempt, reset the cookie to zero; this may repeat entries already seen.

A cookie is provider-specific progress, not a durable cursor or a directory snapshot. Stale or arbitrary cookies are not uniformly rejected. If the path, publications, directory contents or media change, restart at zero; reusing an old cookie can skip or repeat entries or reach an apparent end. IOC-FAT may reopen a directory and skip entries to reconstruct its position rather than retain an open cursor indefinitely.

Completion also has provider-specific limits. Recovery enumeration treats a failed entry lookup as completion. IOC-FAT can return the entries already completed when a later directory read or output copy fails, including zero if none completed. Thus a successful zero count ends the caller's loop, but does not universally prove error-free traversal. The implementation is in [object syscall admission](../kernel/syscall/object.c), the [router](../kernel/vfs/router.c), the [system provider](../kernel/vfs/system.c) and [IOC-FAT enumeration](../drivers/iocfat/iocfat.c).

### Current directories and synchronous children

A file-launched process inherits its CWD and receives a separate, immutable canonical origin. Before changing windows, VFS stages the resolved path in fixed PATH input B. [Services](../kernel/syscall/process_state.c) copies it into one of 32 128-byte origin rows indexed by slot. A start without a source clears that row. A repeated internal start refreshes the origin and retains the existing CWD and standard handles. A refused services visit changes none of them. A later CWD change affects relative lookups and leaves the origin intact. `EXEC_ORIGIN` copies that path into caller storage for reopening. Rollback and exit retire the slot. The path does not hold the source open. Normal open and format checks apply to missing or replaced media, including the possibility of a compatible file replacing the source at the same path.

The CWD is process state rather than mutable global state of the external filesystem. A relative path is normalized against that state before selecting a root provider. The namespace can therefore represent a recovery or device directory as well as an external one.

Changing a child's CWD leaves its parent's directory intact. A foreground start gives the child fresh tags for available standard objects, temporarily disabling use of the lender's tags. An explicit redirection accepts compatible, independently bound, non-exclusive objects. A duplicate tag for the same foreground object is refused. During a loan the parent's row carries temporary owner 40h plus borrower slot, retaining its last-user reference. Rollback or borrower exit restores custody. Lender exit releases its own loaned rows. Other file cursors and device claims remain with their owner.

## From bind to exit

Boot validates ROMFS, clears namespace state and installs the ROMFS FILE endpoint's row before publications and drivers complete setup. Bind proceeds in order:

1. Normalize the path, route it and open the object with a nucleus call to its endpoint.
2. Apply the exclusivity rule (below): an exclusive bind of an object another channel holds exclusively is `EBUSY`.
3. Allocate the channel row. With no row free the bind is `EMFILE` before any provider call beyond the open.
4. For an exclusive device bind, send `KOS_OP_ACQUIRE` to the endpoint; if it refuses, the row is withdrawn.

A failure after step 1 releases the opened object, so nothing is left held, and a refused bind sends no ACQUIRE or RELEASE.

**Exclusivity rule.** At most one channel holds an object exclusively. An exclusive bind is refused only by another exclusive holder. Ordinary binds coexist with the holder in both directions: an ordinary bind succeeds while the object is held exclusively, and an exclusive bind succeeds while ordinary channels name the object. The device, not the namespace, gates the operations only the holder may perform.

A pathless [BIND control](../abi/kos/object.h) validates the live tag, owner and protocol without opening a name or probing a device. Type queries match FILE providers or the actual endpoint and object of a published device. Each process can mint one ordinary VIDEO guard from a public VIDEO row. This unpublished object supports only lifetime management. The exclusive drawing object is also private and reaches the provider through the same channel table. Ordinary rows cannot subscribe on its behalf. Only a guarded owner can consume the drawing row with a preserving yield. See [drawing and preservation](devices.md#drawing-and-preservation).

Unbind and process exit release rows the same way:

1. The row's owner becomes FFh, with the tag kept.
2. The event registrations keyed by that owner and handle are dropped. If there were any, the endpoint receives `KOS_OP_SUBSCRIBE` with `DE` = 0 (unsubscribe) for the object, whether or not other channels still name it, so an event source stops posting to a registration that no longer exists.
3. If the endpoint declares release, it receives `KOS_OP_RELEASE` (`C` = object): with `DE` = 1 when the row was the exclusive holder, so the device can restore what the holder changed, even if ordinary channels remain; otherwise with `DE` = 0 only when no other live row names the same (endpoint, object).

Exit then drops any remaining subscriptions and the owner's CWD and origin slot. A parent's channels, CWD and origin survive a synchronous child's execution.

`/system` open records belong to the ROMFS endpoint; `/fs` FILE and DIR ids refer to the filesystem provider's table. The exclusive flag lives in the channel row, so the exclusivity rule and the exclusive release follow the row.

`NOTIFY` subscribes to events on a channel. It checks the channel row the same way the core does and sends `KOS_OP_SUBSCRIBE` to the row's endpoint as a nucleus call, without resolving a path again. An endpoint with no installed row is `ENODEV`; one that does not declare events is `ENOTSUP`.

Exec opens its program the same way bind does, but holds the (endpoint, object) itself rather than in a channel row. It reads the program's segments with nucleus `READ` calls that name the child's pages directly, and releases the object whether the load succeeds or fails.

### Why the router needs fixed workspace

Path normalization and provider mediation require temporary memory. A provider call can displace the caller's CODE window. A path string or saved route record in that window would become inaccessible for the duration of the call. Stable workspace in the fixed nucleus allows a normalized path to cross such a boundary; a provider reached by a nucleus call reads a name from fixed or common memory, never from the caller's CODE window.

The [workspace](../kernel/vfs/workspace.c) is one 512-byte buffer: four 128-byte path slots alias the same bytes used for data staging. Callers must finish using temporary pointers before another operation reuses those bytes. A persistent binding records provider identity in the channel table instead.

Serialization is a control-flow requirement, **not a blocking workspace lock**. Ordinary calls run synchronously, and dispatch cannot change process during a VFS operation. Separate CWD slots preserve process state; they do not provide separate scratch buffers. A provider callback must not re-enter the router while an outer operation still depends on that workspace: the nested call can overwrite live data rather than wait. Driver dependency calls have their own [dispatch restrictions](devices.md#restrictions-during-dispatch), which do not grant router reentrancy.

The optional `KOS_VFS_WS_GUARD` diagnostic panics on overlapping PATH and DATA views. It is disabled by default, allows same-view entry, and is neither a lock nor a complete reentrancy check. Callers must respect workspace lifetimes in either build.

### Failure and namespace extensibility

Routing errors and provider errors arise at different points. A missing root or incompatible object can be rejected before entering a driver. An external file operation can fail after the path resolved and the provider began processing it. The namespace cannot turn all such operations into atomic transactions; it owns the local binding and dispatch state, not the ability to reverse storage or hardware effects.

Another filesystem provider would implement the FILE and FS operations appropriate to its media, including its own file instances and name operations. The root routing and channel mechanism need not know the new media's allocation scheme or transport. Applications using those protocols do not need to acquire a new vocabulary simply because the underlying storage implementation changes.

## Temporary and cached identities

Do not retain normalized-workspace pointers across workspace release or another operation. Provider calls must preserve stable metadata across prepared CODE and DATA changes. Provider object ids, request tokens and temporary spans have their own shorter lifetimes. A handle is checked against its row on every call; holding a handle does not establish permanent identity, and a row released and bound again issues a new tag.

## Routing and enumeration failures

Unknown routes, absent filesystem endpoint, wrong object kinds and read-only recovery operations return their specific source-defined errors. Prior provider allocations/output can precede a later failure; release paths often discard provider status while clearing local ownership.

The [enumeration contract](#enumerating-a-namespace) covers partial output and provider completion behavior. Internally, `vfs_room` uses 16-bit subtraction and relies on admission having checked space for at least one whole record.

Path and arithmetic limits are concrete:

- Public paths contain at most 127 bytes; canonical paths, including the CWD prefix for relative names, must fit the 128-byte path slot including the terminating NUL. Components are limited to 63 bytes (`KFS_NAME_MAX` is 64 in the [filesystem ABI](../abi/kos/fs.h)). Namespace enumeration records have a separate 24-byte name field in the [object ABI](../abi/kos/object.h); it is not the path-component buffer.
- Internal callers of [`vfs_path_normalize_at`](../kernel/vfs/path.c) must provide distinct input/output buffers and space for separators and the final NUL. Its component-capacity check does not reject every one-byte-short buffer when appending below the root, so callers cannot rely on that check alone.
- IOC-FAT seek arithmetic uses 32-bit offsets without a general overflow guard. Callers must keep the calculation in range; see [FILE operations](filesystem.md#the-file-protocol-type-file) and [Partial writes and retry](filesystem.md#partial-writes-and-retry).

## Finite tables and workspace

Channel rows, endpoint rows, CWD slots, publications and workspace are finite independent resources. Each process has 16 channel rows, the endpoint table 16 rows and CWD 32 owner slots. The publication registry has 16 global rows (`VFS_NS_PUB_MAX`), shared by device publications and grouping nodes; publishing objects does not allocate a separate registry per process. These limits are defined in [vfs.h](../kernel/vfs/vfs.h).

A channel call's buffer is at most 4096 bytes; application stream libraries split larger operations. Callers can use successive synchronous operations once the previous operation has finished with shared scratch memory. Nested router calls must follow the [workspace lifetime rules](#why-the-router-needs-fixed-workspace); there is no queue or lock that makes them safe automatically.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Router](../kernel/vfs/router.c) | Root routing, open, bind, enumeration, namespace operations |
| [Path normalization](../kernel/vfs/path.c), [workspace](../kernel/vfs/workspace.c) | Canonical paths and serialized stable storage |
| [Channel/CWD lifecycle](../kernel/vfs/handles.c) | Channel rows, standard channels, release and exit |
| [Channel-call core](../kernel/ipc/ipc_call.asm) | `RST 20h` admission, endpoint and channel tables, nucleus calls |
| [Device provider](../kernel/vfs/dev.c) | Publications, grouping and exclusive ownership |
| [Filesystem mediation](../kernel/vfs/fs.c) | Opens and name operations on the filesystem endpoint |
| [System provider](../kernel/vfs/system.c) | `/system` names, enumeration and STAT |
| [ROMFS FILE endpoint](../kernel/romfs/endpoint.c) | Open records, READ, SEEK and META for `/system` files |
| [Object syscall](../kernel/syscall/object.c) | Low-window validation and result channels |

## Further reading

[Architecture](architecture.md) · [Files](filesystem.md) · [Devices](devices.md) · [ROMFS](romfs-format.md) · [ABI](abi.md)
