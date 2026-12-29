# KRES containers and resource lifetime

## Working with named resources

An application can have hundreds of logically independent assets without needing hundreds of simultaneous filesystem objects. An illustrated adventure might have a picture, a room description, a hotspot table and several sounds for each location. A compiler workspace might have source modules, intermediate representations and diagnostics. Keeping every such object in a separate file makes distribution inconvenient and forces the target to open, close and resolve names repeatedly through a storage provider with finite open-file capacity.

KRES takes the WAD-style approach: package these logical objects into an ordinary backing file, and let a user-space library locate each one by name. It does not extend the operating system's namespace, install a filesystem driver or add another on-media allocation layer to the nucleus. The application still opens a file through the usual SDK; the library interprets ranges of that file as independently named resources.

```mermaid
flowchart TB
    App["Application: picture, sound, text or program resource"] --> KRES["libkres: names, catalog, cursors, allocation and commit"]
    KRES --> File["Ordinary backing file"]
    File --> SDK["SDK FILE / VFS / provider"]
    SDK --> Storage["Storage"]
```

A KRES container is therefore a packaging and resource-management abstraction. A resource has a logical length, a byte cursor and one contiguous allocation of backing-file records. It is not a miniature filesystem node with its own permissions, parent directory or chain of extents. Keeping that model narrow makes resource lookup and transfers tractable on the target and lets host utilities share the same portable format and core.

### Flat names and logical cursors

Names are flat keys in the catalog. The application can choose a convention that looks hierarchical, for example:

```text
rooms/house/west.image
rooms/house/west.hotspots
music/forest.ztr
```

The slash is an ordinary name byte, not a directory separator interpreted by KRES. There is no implicit creation of a parent object and no traversal of directory entries. The application owns the meaning of its naming convention. The exact byte comparison, length and validity rules are in the [format specification](kres-format.md).

A resource descriptor translates its logical offset to the backing file's record allocation. Multiple descriptors may refer to different resources in one open container without consuming a separate OS file handle for each. They have independent logical cursors, but operations still serialize access to the backing file and core scratch. This distinction is important for a player and a renderer sharing one asset container: they can keep their own resource positions, but must not treat the underlying seek/read sequence as concurrently reentrant.

## Adapters and backing files

The portable core uses an installed callback adapter and borrowed context. Host and native adapters share container logic while differing in allocation, seek/read/count and filesystem semantics. KRES is above FILE/reader APIs; it is not a VFS provider or a concurrent filesystem.

The core's portability comes from placing the platform-specific work behind adapters. It needs to read and write bounded byte ranges, move the backing cursor, synchronize storage and perform the file operations required by maintenance. The host can satisfy those requests using its filesystem and heap. The native adapter uses the SDK's FILE interface and can put larger metadata working sets into XMEM.

The same container and catalog semantics apply on both platforms. The differences in adapter capacities and failure behavior are real, however: a catalog can fit the file format while exceeding the program’s working memory, and the host's file-replacement semantics cannot simply be assumed on the target. Use the adapter’s documented sync and replacement behavior when deciding how to save changes.

## Core, cache and staged loaders

Core record/header/catalog code parses metadata, lookup/read code exposes resources, mutation code maintains a working catalog, verify checks full structure, builder creates sealed output and compaction swaps files. Memory/XMEM catalog backends supply sorted working storage and sealed lookup caches. Load descriptors integrate bounded windows with prepared views.

### Resources, capacity and the catalog

KRES organizes storage in 512-byte records. Each live catalog entry names an extent by its starting record and allocated record count, and separately records the number of logical bytes used. The distinction between allocated capacity and logical size allows an editor to grow a resource within its existing allocation without relocating adjacent resources.

```mermaid
flowchart TB
    Entry["Catalog entry: scene
Start record: r
Capacity: 3 records = 1536 bytes
Used: 900 bytes"] --> Extent
    subgraph Extent["Allocated extent: 1536 bytes"]
        direction LR
        R0["Record r: 512 used"] ~~~ R1["Record r + 1: 388 used, 124 spare"] ~~~ R2["Record r + 2: 512 spare"]
    end
    R0 -.-> Logical["Logical resource: 512 + 388 = 900 bytes"]
    R1 -.-> Logical
```

The bytes after the used extent do not become readable data merely because they belong to the allocation. A resource read stops at its logical end. A resource can be shrunk without necessarily releasing its spare capacity, and a later explicit growth operation can expose additional bytes according to the mutation contract.

The sorted catalog is the link between the flat name and its storage. Moving an entry within the catalog does not mean that the corresponding resource bytes have moved. Conversely, relocating a resource changes its extent without necessarily changing its name. Resource descriptors and cached lookup metadata therefore have to account for catalog changes; a stale entry index alone is not a durable identity.

## Container admission

An open container supplies named entries and checks the catalog geometry. Use `kres_verify` for full structural verification, including live overlaps. Use the [KRES format](kres-format.md) for offsets, record encoding, CRC coverage and commit order.

### Mutable and sealed containers

There are two storage layouts for different phases of an application's lifecycle. A mutable container is intended for editing. It has working catalog state and alternate committed catalog areas. It can reserve extra capacity for a resource that is expected to grow. A sealed container is prepared as a read-only distribution artifact: resources are packed into their final extents and the catalog is appended after them. There is no need to maintain an inactive mutable catalog for a container that will not be edited in place.

```mermaid
flowchart TB
    subgraph Mutable["Mutable layout, schematic"]
        direction LR
        MH["Header: active catalog selection"] ~~~ MA["Catalog A"] ~~~ MB["Catalog B"] ~~~ MR["Resource"] ~~~ MS["Spare"] ~~~ Old["Abandoned extent"] ~~~ MR2["Resource …"]
    end
    Mutable -.-> Mark["Allocation mark advances as new extents are reserved"]
    subgraph Sealed["Sealed layout, schematic"]
        direction LR
        SH["Header"] ~~~ S1["Resource 1"] ~~~ S2["Resource 2 …"] ~~~ SN["Resource N"] ~~~ SC["Sorted catalog"]
    end
```

Both layouts expose the same basic resource abstraction to a reader. A game can use a mutable container during asset preparation and ship a sealed container without changing the decoder that consumes the resources. A sealed file is rebuilt if its contents must change. This is a useful distinction from general-purpose file archives: sealing is a layout and mutability decision, not compression of the resource payload.

Opening a container reads and checks the metadata needed to use its catalog. Run `kres_verify` to check resource extents and overlaps, especially for containers produced elsewhere. Check the image, music or other asset formats separately: a valid KRES directory says nothing about how those payloads are encoded.

## Catalog storage and descriptor lifetimes

Core operations share one installed adapter/context and a 512-byte scratch buffer, so run them one at a time. Install an adapter only while no operation is using the previous one. Plain install clears the cache but leaves mutation/catalog hooks unchanged. The application supplies container, resource, iterator and load descriptors and keeps their backing container open. Closing a logical resource only clears its open flag.

Mutable catalogs use host heap or two XMEM stores. Each XMEM store supports up to sixteen 16 KiB chunks, 256 entries each; the first chunk starts at 2 KiB and grows by allocation/copy before replacement. Sealed lookup cache packs names to longest-name+9 bytes and adds 16-bit linear-probe slots. Target pointer, index and mask widths can limit the cache before the file format’s entry limit is reached.

### Working catalogs and lookup caches

A writable container needs a catalog that can be edited before the next committed version is published. Inserting a name at its sorted position, deleting an entry or relocating an extent changes that working set. The target cannot reserve primary-address-space storage for every possible catalog size. Instead the mutable catalog backend grows in XMEM chunks. A small container can begin with a small store and obtain more space only as its catalog requires it.

The sealed lookup cache addresses another problem. A read-only application may repeatedly look up names in a large catalog. It need not acquire mutation machinery just to read those resources. A cache can trade extended or ordinary memory for faster lookup while the underlying sorted catalog remains the authoritative file representation. It does not change the format's naming semantics.

The file's representable entry count, the working catalog's allocated storage and the cache's indexing limits are independent ceilings. A host utility may have enough heap to process a container that the target cannot fit in its mutable store or lookup cache. Such a file can be valid but too large for the chosen target workflow. Use the host tools for work that exceeds the target’s catalog or cache capacity.

Descriptor lifetime is equally important. A resource descriptor borrows an open container, and the container borrows its adapter/context. A resource iterator or staged load may in turn borrow those objects. Keep all the predecessors alive until the last dependent operation has finished. Copying a descriptor does not duplicate the underlying file or create another independently owned container.

## Reading, changing and staging resources

Reading looks up the catalog entry and advances the resource cursor. Seek can move past the logical end, but writing from that position is rejected. Some lookup errors are reported as `ENOENT`. A resource opened from a writable container can remain writable regardless of get flags; use the container’s writable state when deciding whether edits are allowed.

Mutation writes payload in place. Flush orders payload sync, inactive catalog write/sync, selecting header write/sync and publication of clean local metadata. This keeps metadata writes in order, but does not undo payload changes or make every interrupted save recoverable. Relocation reserves destination space before copying, with partial effects possible before final catalog store.

A loader seeks each step, opens/clips a destination window, loops bounded positive short reads, attempts CLOSE, then advances progress only after successful reads. KEEP retains a closed prepared descriptor at completion. A separate xload show operation activates it; caller closes a shown view before stepping/canceling. Cancel attempts RELEASE and clears progress even if release fails.

The sealed builder starts with an invalid header, writes resources (even empty entries receive a record), appends sorted catalog and syncs before final sealed header/sync. Compaction builds a temporary, renames original to recovery, promotes temporary, then unlinks recovery.

### Allocation, growth and abandoned extents

A mutable container does not need a general free-space allocator. New resource capacity can be appended at the allocation mark. An update within an existing capacity modifies that resource in place. When capacity is insufficient, KRES reserves a larger extent, copies the existing bytes and eventually publishes the new location through the catalog. The former extent becomes abandoned rather than being reused immediately.

For example, suppose resource A occupies records 20–21, with B in records 22–23. A now needs three records. Moving B to enlarge A in place would turn one resource edit into a cascade of unrelated moves. KRES instead allocates a new extent after the current allocation mark, copies A and updates its working catalog entry.

```mermaid
flowchart TB
    Before["Before: A extent, B extent, allocation mark"] -->|Grow A into a new extent| After["After: old A extent, unchanged B extent, new larger A extent, new allocation mark"]
    After --> Catalog["Update A catalog entry: new start and capacity"]
    After --> B["B remains at its original location"]
```

Deletion likewise removes the live catalog reference; the old bytes need not be immediately reclaimed. This deliberately makes ordinary allocation simple and predictable at the cost of abandoned space accumulating over an editing session. Reclaiming that space is a separate maintenance operation, not a hidden consequence of an ordinary resource write.

Because updates to existing allocations are in place, it is essential to distinguish the metadata transaction from payload modifications. Selecting an older catalog does not roll back bytes that were overwritten at an extent still named by that catalog.

### The mutable commit sequence

A flush publishes the working catalog as the next committed version. The currently selected catalog must not be overwritten while a new catalog is being assembled, since the header may still refer to it. The alternate area allows the system to prepare the replacement first. If that area does not have sufficient capacity, its replacement extent is allocated at the mark rather than overwriting the active area.

```mermaid
flowchart TB
    Before["Header selects catalog A
A active; B inactive"] --> Payload["1. Write and sync payload changes"]
    Payload --> Catalog["2. Write and sync new catalog B
Relocate inactive area if needed"]
    Catalog --> Header["3. Write and sync header selecting B"]
    Header --> Local["4. Publish clean local metadata"]
    Local --> After["Header selects catalog B
B active; A inactive"]
```

The ordering ensures that the selecting header is not intentionally published before the new catalog has been written and synchronized. Until the header is changed, the previous catalog remains the one named by the old metadata. If header sync fails, the new header may already have reached storage. Recovery also depends on how the medium handles sync and interrupted header writes. KRES orders these writes but keeps no journal, so an interrupted save can still leave a damaged container.

This tradeoff suits a resource editor that changes a working catalog and commits it at explicit boundaries. It avoids publishing a catalog change for every individual payload write, while preserving a clear point at which the application must check for errors. Check flush and close results, and keep a separate copy of project data you cannot afford to lose.

### Compaction and sealing

Compaction rebuilds the live catalog and resource extents into another backing file. It can preserve reserved capacity, pack tightly or produce sealed output according to the selected operation. Unlike a normal update, it has to read and copy the live resource set; it is therefore naturally a maintenance workflow and can consume both source and destination file contexts as well as temporary storage space.

```mermaid
flowchart TB
    Old["Old: header, catalogs, A, abandoned extent, B, abandoned extent, C, …"] -->|Copy only live entries| New["New: header, catalogs, A, B, C, …"]
```

The target keeps the original under a recovery name while promoting the temporary file. The rename steps can fail independently, and the short-read cases below can leave an incomplete copy. Check the replacement before relying on it and keep the source copy until that check succeeds.

A sealed builder similarly separates writing resource data from publishing valid metadata. It begins with an invalid header, appends resource extents and the final sorted catalog, synchronizes, and then writes the header that makes the completed container recognizable. The header-last order is meaningful even when the resource count was not known at the start. It permits a host asset pipeline to stream the resources and construct the final directory once it knows the contents.

### Loading into the mapped memory model

A resource can be much larger than the logical zone available to the application. Staged loading turns that into a sequence of bounded operations. The destination object owns the complete allocation, while a view exposes the portion that the next I/O request can reach. The loader tracks a logical progress offset independent of the temporary pointer returned by the mapping layer.

```mermaid
flowchart TB
    Resource["KRES resource: logical byte range"] --> Offset["Select step offset and bounded length"]
    Offset --> View["Prepare and open destination DATA view"]
    View --> Copy["Reader copies bytes within the returned span"]
    Copy --> Object["Bytes stored in XMEM object pages"]
    Object --> Close["Close view before next step"]
    Close -->|Advance by completed progress| Offset
```

The usable view span can be shorter than the requested amount, particularly if the current object offset is not page-aligned. The loader must respect the actual span, advance only according to completed progress and avoid keeping the pointer beyond the view's lifetime. Retaining a closed prepared descriptor with KEEP reduces setup for the next consumer; opening it later is still a separate action. A decoder or renderer receiving the pointer must finish with it before the caller closes or replaces that view.

### Loading a resource that spans a window

A picture viewer can keep one container and one resource descriptor open for the whole image. For each step, select the next resource offset and request the space left in the destination zone. Use the span returned by preparation, which can end at either the zone boundary or the end of the object. Finish the bounded reads before closing that view. Advance the application cursor after a successful step. A failed step can have copied a prefix at the same offset.

KEEP lets a finished load retain its prepared descriptor. Show it while a renderer needs its pointer, close the shown view, then release the descriptor and object. Close the resource before its container and keep the adapter context alive through both closes. Two copied descriptors borrowing one container cannot release that container independently.

### A practical asset-packaging workflow

On the host, prepare the [mode-specific image data](gfx-sdk.md#choosing-a-pixel-representation) and the [encoded music streams](snd-sdk.md), choose a stable naming convention and build a sealed container. Verify its structure and, separately, the application formats carried by the resources. The container cannot know that an entry named with a music suffix is valid ZTR or that a particular image fits the viewer's mode.

On the target, open the container once, obtain a resource descriptor for an image and use a staged loader or bounded reads to supply libgfx. A sound player can use a reader over a separate music resource in that same container. The readers retain independent logical positions but depend on the same backing object, so foreground accesses must remain serialized. Close the sound reader/player and any image views before closing the container. The architecture avoids opening a new physical file for every logical asset without requiring a new filesystem or a special kernel service.

## Serialization and ownership

Keep each borrowed container, backend and context alive at the same address until its descriptors are no longer used. Closing a container does not find and invalidate copied descriptors. Relocating or deleting a resource can also leave another descriptor stale; the epoch/start lookup handles some changes, but does not keep every outstanding descriptor in sync.

Adapters must return counts within the requested length and keep scratch buffers and mappings valid throughout an operation. Their sync and rename behavior determines how saves and replacements work. The KonaOS adapter splits reads at 4096 bytes, and the core continues after short reads. The adapter makes one SDK call per write, so a write larger than the 4096-byte limit fails. SDK 0.6.0 divides valid FILE transfers into requests of at most 512 bytes. Closing an active view and releasing its prepared descriptor are separate steps.

## Partial effects and recovery

Errors can leave payload bytes, file size, capacity growth, append marks or descriptor/catalog fields changed. Header sync may fail after the selecting header was written. Container close attempts flush/close/store release, ignores secondary errors and clears opened state; an ignored error can leave storage cleanup unfinished.

Loader read failure can modify destination bytes without advancing progress; retry repeats that whole step. CLOSE/END/RELEASE errors are ignored. XMEM store release can discard metadata even when `xfree` fails. adapter close discards its slot even on failure; seek accepts any nonnegative returned position. swap names truncate and can collide, especially short extensions.

Compaction suppresses negative iterator termination. A zero short read in sealed copy can abort yet return zero, allowing the outer swap; nonzero short results remain positive. Remaining lengths narrowed before the 512-byte clamp can become zero at 65536 multiples; zero-count host writes can leave zero-fill loops without progress. Final recovery unlink can fail after replacement; attempted recovery rename failure is ignored. These errors can leave an incomplete replacement or a recovery file that still needs attention.

## Container and target capacities

Record/name capacities are format limits; RAM/XMEM caches and signed target counts impose tighter runtime limits. Full overlap verification uses a 4096-record bitmap window in shared scratch plus a separate record cache. xget caps returned bytes by caller max and 32767. Choose catalog and cache sizes for the target’s available memory, and measure throughput with the chosen adapter. The format’s maximum sizes do not describe the cost or failure behavior of compaction.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Layout](../user/sdk/kres/src/kres_layout.h), [records](../user/sdk/kres/src/kres_records.c), [verify](../user/sdk/kres/src/kres_verify.c) | Record decoding and structural checks |
| [Read](../user/sdk/kres/src/kres_read.c), [mutation](../user/sdk/kres/src/kres_mut.c) | Resource cursors, working catalog and commit |
| [Load](../user/sdk/kres/src/kres_load.c), [XMEM windows](../user/sdk/kres/konaos/kres_xmem.c) | Step progress and prepared/active views |
| [adapter](../user/sdk/kres/konaos/kres_adapter.c), [mutable adapter](../user/sdk/kres/konaos/kres_adapter_mut.c) | FILE slots and filesystem names |
| [XMEM catalog](../user/sdk/kres/konaos/kres_cache_xmem.c), [sealed cache](../user/sdk/kres/src/kres_catalog.c) | Storage growth and lookup publication |
| [Builder](../user/sdk/kres/src/kres_build.c), [compaction](../user/sdk/kres/src/kres_compact.c) | Ordered output and file replacement |
| [Host CLI/adapter](../tools/kres/main.c) | Host callbacks and command dispatch |

## Further reading

[Files/readers](filesystem.md) · [SDK](sdk.md) · [Memory/views](memory.md) · [Graphics](gfx-sdk.md) · [Audio](snd-sdk.md)

For sealed native application distribution and origin-based resource access, see [APP packages](app-sdk.md).
