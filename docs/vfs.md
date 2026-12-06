# Namespace, handles and providers

## The namespace

An application should not have to know whether the bytes it wants reside in the recovery ROM or on the SD card, nor which physical device implements its console. KonaOS provides a single naming and binding mechanism for these otherwise unrelated resources. The namespace gives the application a way to find a provider; the protocol and handle give it a way to continue working with the object after that initial lookup.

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

The router selects a provider from the path's root. Device publications associate names with typed endpoints, while grouping nodes make those names discoverable. The system provider implements read-only ROMFS file cursors inside the nucleus. The external filesystem provider owns its own open files and directories; the nucleus forwards operations to it and records the returned object ids in handle rows.

The handle table connects each process-local number to a protocol, endpoint and object. The nucleus also keeps each process's CWD, so relative names can be resolved before entering a provider. The sections below follow these bindings from creation to release and explain why routing uses fixed scratch memory across mapped-code calls.

## Paths and bindings

`bind` returns an opaque process-owned handle plus actual protocol type. A handle is not a physical page, provider object id or endpoint index. CALL validates handle/structural arguments, then forwards protocol status under the [register ABI](abi.md). UNBIND performs local release; ignored provider cleanup does not make release atomic.

Paths contain 1–127 non-NUL bytes. Canonicalization handles separators, relative CWD and dot components under [path implementation](../kernel/vfs/path.c). The [enumeration contract](#enumerating-a-namespace) describes the caller-owned cookie and output array. [Protocol definitions](../abi/kos/protocol.h) own provider operations.

### Names and instances have different lifetimes

Resolving a path answers the question "which object or provider does this name refer to now?" A binding establishes an instance with a lifetime: a file cursor, a device claim or another provider-specific object. Once the binding exists, the application uses a local handle to refer to that instance. In a file read there is no reason to normalize the original path again; the provider already knows the file associated with its cursor.

```mermaid
flowchart TB
    Path["/fs/ART/FRAME.KIM"] --> Name["Canonical name"]
    Name --> Route["Root route"]
    Route --> Open["Provider OPEN"]
    Open --> Instance["Provider instance identity"]
    Instance --> Handle["Handle row<br/>Owner, number, protocol, endpoint, object and flags"]
    Handle --> Read["CALL READ uses this row"]
```

Path lookup and provider OPEN happen once per bind. Each later CALL READ uses the existing handle row without repeating that prefix.

These identities must not be collapsed into one integer. An endpoint identifies executable dispatch code, an object identifies its provider-side instance, and a handle identifies a process's binding. The same endpoint can implement many objects. The same numerical handle can be in use simultaneously in a parent and a child, but resolves to different rows. Unbinding releases the local relationship and, where necessary, requests provider cleanup.

A namespace operation such as STAT or RENAME, by contrast, operates on a name. It does not necessarily require the caller to maintain an open FILE object for that name. This distinction is why there are both FILE and FS protocols rather than one collection of operations all taking a file cursor.

## Process handles and CWD

A single table of **12 handle rows serves the whole system**, as defined by `VFS_HANDLE_MAX` in [vfs.h](../kernel/vfs/vfs.h). Handle numbers are process-local: standard stdout/stdin are 1/2, ordinary binds begin at 3. Rows retain owner, protocol and provider identity; identical numbers in different processes identify different rows. There is no separate per-process quota: one process can occupy all 12 rows, but standard handles and suspended parents' handles all draw from that same pool. With both standard handles and no other owners, ten rows remain for ordinary bindings. BIND reports `EMFILE` when the pool is exhausted.

CWD has one canonical-path slot for each execution-depth owner, with four slots under `KOS_EXEC_MAX_DEPTH` in [process.h](../abi/kos/process.h). A child receives a copied CWD and fresh console bindings, not inherited FILE cursors or arbitrary parent handles. During EXEC, the loader calls `vfs_process_start`, which creates new stdout/stdin rows pointing to the current `/console` publication's endpoint and object—the same console service, not a newly created console. It does not copy the parent's rows or call provider acquisition for these standard bindings. If the publication is missing or the handle pool fills, startup can continue with absent or partial standard bindings. See [handle startup](../kernel/vfs/handles.c) and [From shell to child and back](architecture.md#5-from-shell-to-child-and-back).

### Resolving a relative name

A shell with CWD `/fs/SONGS` can open `../ART/FRAME.KIM`. Normalization produces `/fs/ART/FRAME.KIM`. The first component chooses the filesystem provider, which receives the suffix and returns its own identity for the open file. The router records that identity in a process handle row. Subsequent reads use the row without traversing the path again. Removing a handle releases that binding. A second open can have a different cursor even when it resolves to the same path.

### Enumerating a namespace

Root and device-group enumeration synthesize entries from registered providers and publications. A displayed grouping need not be bindable or support the operations of a leaf. `NS_ENUM` uses the [object ABI](../abi/kos/object.h): a caller-owned 16-bit cookie and an output array of 28-byte namespace records. The output buffer must hold at least one complete record.

1. Set the cookie to zero to start enumerating a path.
2. On success, consume exactly the returned count of records (`HL`, also written to the argument block's `count`). Keep the returned cookie and use the same path on the next call.
3. Continue after any positive count, even if the array was only partly filled. A short batch alone does not mean completion. A successful zero count ends this enumeration attempt.
4. On a carry-set error, stop consuming output. The syscall leaves the argument block's cookie and count unchanged, but the output buffer may already contain partial writes. Those old fields do not describe a successful batch. To begin a fresh attempt, reset the cookie to zero; this may repeat entries already seen.

A cookie is provider-specific progress, not a durable cursor or a directory snapshot. Stale or arbitrary cookies are not uniformly rejected. If the path, publications, directory contents or media change, restart at zero; reusing an old cookie can skip or repeat entries or reach an apparent end. IOC-FAT may reopen a directory and skip entries to reconstruct its position rather than retain an open cursor indefinitely.

Completion also has provider-specific limits. Recovery enumeration treats a failed entry lookup as completion. IOC-FAT can return the entries already completed when a later directory read or output copy fails, including zero if none completed. Thus a successful zero count ends the caller's loop, but does not universally prove error-free traversal. The implementation is in [object syscall admission](../kernel/syscall/object.c), the [router](../kernel/vfs/router.c), the [system provider](../kernel/vfs/system.c) and [IOC-FAT enumeration](../drivers/iocfat/iocfat.c).

### Current directories and synchronous children

The CWD is process state rather than mutable global state of the external filesystem. A relative path is normalized against that state before selecting a root provider. The namespace can therefore represent a recovery or device directory as well as an external one.

When the shell starts a child, the child begins with a copy of the shell's location. The child may change its CWD without changing the shell's saved location. It does not receive the shell's open files or device claims by virtue of having the same directory. The two computations are suspended and restored according to native execution, and their bindings belong to their respective owners. Fresh standard console handles, when available, provide ordinary input/output for the new process.

## From bind to exit

Boot validates ROMFS, clears filesystem/namespace state and installs the in-process recovery FILE endpoint before publications/drivers complete setup. Bind normalizes/resolves the path, acquires any provider object and allocates the process handle. Unbind invokes provider release where required, removes the handle's event state and clears its local row.

Process exit releases handles first, then residual subscriptions and CWD. Parent handles/CWD survive synchronous child execution. `/system` cursor state is nucleus-owned per bound handle; `/fs` FILE/DIR ids refer to the external provider's table. Device exclusive flags belong to handle rows and govern conflicts/release notification.

### Why the router needs fixed workspace

Path normalization and provider mediation require temporary memory. On Mk2, code may execute in a cold window while the provider it calls displaces that window. A path string or a saved route record that lives in the displaced set would no longer refer to the original bytes when the driver attempts to use it. Stable workspace in the fixed nucleus allows a normalized path to cross such a boundary.

The [workspace](../kernel/vfs/workspace.c) is one 512-byte buffer: four 128-byte path slots alias the same bytes used for data staging. Callers must finish using temporary pointers before another operation reuses those bytes. A persistent binding records provider identity in the handle table instead.

Serialization is a control-flow requirement, **not a blocking workspace lock**. Ordinary calls run synchronously, and a suspended parent does not run VFS calls alongside its child. Separate CWD slots preserve process state; they do not provide separate scratch buffers. A provider callback must not re-enter the router while an outer operation still depends on that workspace: the nested call can overwrite live data rather than wait. Driver dependency calls have their own [dispatch restrictions](devices.md#restrictions-during-dispatch), which do not grant router reentrancy.

The optional `KOS_VFS_WS_GUARD` diagnostic panics on overlapping PATH and DATA views. It is disabled by default, allows same-view entry, and is neither a lock nor a complete reentrancy check. Callers must respect workspace lifetimes in either build.

### Failure and namespace extensibility

Routing errors and provider errors arise at different points. A missing root or incompatible object can be rejected before entering a driver. An external file operation can fail after the path resolved and the provider began processing it. The namespace cannot turn all such operations into atomic transactions; it owns the local binding and dispatch state, not the ability to reverse storage or hardware effects.

Another filesystem provider would implement the FILE and FS operations appropriate to its media, including its own file instances and name operations. The root routing and handle mechanism need not know the new media's allocation scheme or transport. Applications using those protocols do not need to acquire a new vocabulary simply because the underlying storage implementation changes.

## Temporary and cached identities

Do not retain normalized-workspace pointers across workspace release or another operation. Driver calls must preserve stable metadata across cold-set remaps. Provider object ids, descriptors and temporary spans have their own shorter lifetimes. Fixed handle memo hits recheck owner/number/endpoint; a cached pointer does not establish permanent identity.

## Routing and enumeration failures

Unknown routes, absent filesystem endpoint, wrong object kinds and read-only recovery operations return their specific source-defined errors. Prior provider allocations/output can precede a later failure; release paths often discard provider status while clearing local ownership.

The [enumeration contract](#enumerating-a-namespace) covers partial output and provider completion behavior. Internally, `vfs_room` uses 16-bit subtraction and relies on admission having checked space for at least one whole record.

Path and arithmetic limits are concrete:

- Public paths contain at most 127 bytes; canonical paths, including the CWD prefix for relative names, must fit the 128-byte path slot including the terminating NUL. Components are limited to 63 bytes (`KFS_NAME_MAX` is 64 in the [filesystem ABI](../abi/kos/fs.h)). Namespace enumeration records have a separate 24-byte name field in the [object ABI](../abi/kos/object.h); it is not the path-component buffer.
- Internal callers of [`vfs_path_normalize_at`](../kernel/vfs/path.c) must provide distinct input/output buffers and space for separators and the final NUL. Its component-capacity check does not reject every one-byte-short buffer when appending below the root, so callers cannot rely on that check alone.
- IOC-FAT seek arithmetic uses 32-bit offsets without a general overflow guard. Callers must keep the calculation in range; see [FILE operations](filesystem.md#the-file-protocol-type-file) and [Partial writes and retry](filesystem.md#partial-writes-and-retry).

## Finite tables and workspace

Handle rows, CWD slots, publications, descriptors and workspace are finite independent resources. The handle pool has 12 global rows and CWD has four owner slots. The publication registry has 16 global rows (`VFS_NS_PUB_MAX`), shared by device publications and grouping nodes; publishing objects does not allocate a separate registry per process. These limits are defined in [vfs.h](../kernel/vfs/vfs.h).

IPC descriptors cap a single captured buffer at 4096 bytes; application stream libraries split larger operations. Callers can use successive synchronous operations once the previous operation has finished with shared scratch memory. Nested router calls must follow the [workspace lifetime rules](#why-the-router-needs-fixed-workspace); there is no queue or lock that makes them safe automatically.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Router](../kernel/vfs/router.c) | Root routing, enumeration, provider calls |
| [Path normalization](../kernel/vfs/path.c), [workspace](../kernel/vfs/workspace.c) | Canonical paths and serialized stable storage |
| [Handle/CWD lifecycle](../kernel/vfs/handles.c) | Process owner rows, startup and release |
| [Device provider](../kernel/vfs/dev.c) | Publications, grouping and exclusive ownership |
| [Filesystem mediation](../kernel/vfs/fs.c) | Provider FILE/DIR/metadata operations |
| [System provider](../kernel/vfs/system.c) | Read-only recovery cursor service |
| [Object syscall](../kernel/syscall/object.c) | Low-window validation and result channels |

## Further reading

[Architecture](architecture.md) · [Files](filesystem.md) · [Devices](devices.md) · [ROMFS](romfs-format.md) · [Native ABI](abi.md)
