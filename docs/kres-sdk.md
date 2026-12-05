# KRES containers and resource lifetime

## Working with named resources

KRES stores named binary resources in record-based containers and provides portable core I/O, mutation, verification, caching and staged loading. [kres.h](../user/sdk/include/kos/kres.h) and [the KonaOS adapter](../user/sdk/include/kos/kres_konaos.h) own public contracts. [The private layout header](../user/sdk/kres/src/kres_layout.h) owns on-disk offsets.

## Adapters and backing files

The portable core uses an installed callback adapter and borrowed context. Host and native adapters share container logic while differing in allocation, seek/read/count and filesystem semantics. KRES is above FILE/reader APIs; it is not a VFS provider or a concurrent filesystem.

## Core, cache and staged loaders

Core record/header/catalog code parses metadata, lookup/read code exposes resources, mutation code maintains a working catalog, verify checks full structure, builder creates sealed output and compaction swaps files. Memory/XMEM catalog backends supply sorted working storage and sealed lookup caches. Load descriptors integrate bounded windows with native prepared views.

## Container admission

An open container supplies named entries and checks the catalog geometry. Use `kres_verify` for full structural verification, including live overlaps. Use the [KRES format](kres-format.md) for offsets, record encoding, CRC coverage and commit order.

## Catalog storage and descriptor lifetimes

One installed borrowed adapter/context and one shared 512-byte scratch buffer serialize core operations. Plain install clears cache but does not clear mutation/catalog hooks; install only while quiescent. Container/resource/iterator/load structs are caller-owned descriptors borrowing a stable open container; logical resource close only clears its open flag.

Mutable catalogs use host heap or two XMEM stores. Each XMEM store supports up to sixteen 16 KiB chunks, 256 entries each; the first chunk starts at 2 KiB and grows by allocation/copy before replacement. Sealed lookup cache packs names to longest-name+9 bytes and adds 16-bit linear-probe slots. Target pointer/index/mask limits prevent a general full-format-count cache guarantee.

## Reading, changing and staging resources

Read resolves catalog entries and advances resource cursors; seek may pass EOF, while write refuses a cursor beyond used EOF. Lookup failures can collapse to `ENOENT`. A resource opened from a writable container can remain writable regardless of get flags; caller policy must follow the actual header contract.

Mutation writes payload in place. Flush orders payload sync, inactive catalog write/sync, selecting header write/sync and publication of clean local metadata. This is ordered metadata commit, not payload rollback or unconditional power-loss durability. Relocation reserves destination space before copying, with partial effects possible before final catalog store.

A loader seeks each step, opens/clips a destination window, loops bounded positive short reads, attempts CLOSE, then advances progress only after successful reads. KEEP retains a closed prepared descriptor at completion. A separate xload show operation activates it; caller closes a shown view before stepping/canceling. Cancel attempts RELEASE and clears progress even if release fails.

The sealed builder starts with an invalid header, writes resources (even empty entries receive a record), appends sorted catalog and syncs before final sealed header/sync. Compaction builds a temporary, renames original to recovery, promotes temporary, then unlinks recovery.

### Loading a resource that spans a window

A picture viewer can keep one container and one resource descriptor open for the whole image. For each step, select the next resource offset and request the space left in the destination zone. Use the span returned by preparation, which can end at either the zone boundary or the end of the object. Finish the bounded reads before closing that view. Advance the application cursor after a successful step. A failed step can have copied a prefix at the same offset.

KEEP lets a finished load retain its prepared descriptor. Show it while a renderer needs its pointer, close the shown view, then release the descriptor and object. Close the resource before its container and keep the adapter context alive through both closes. Two copied descriptors borrowing one container cannot release that container independently.

## Serialization and ownership

Borrowed containers/backends/contexts remain alive and unmoved through every descriptor. No outstanding-descriptor registry atomically invalidates copies on container close. Independent resource descriptors are not automatically coherent after relocation/deletion; epoch/start relookup repairs only the cases the implementation covers.

Adapters must report bounded counts, preserve required scratch/windows and provide their actual sync/rename semantics. Native read splits/caps individual SDK requests at 4096 bytes while core loops continue short reads. Native write forwards one request, so arbitrary large writes inherit descriptor refusal. Closing a shown activation is distinct from releasing a prepared descriptor.

## Partial effects and recovery

Errors can leave payload bytes, file size, capacity growth, append marks or descriptor/catalog fields changed. Header sync may fail after the selecting header was written. Container close attempts flush/close/store release, ignores secondary errors and clears opened state; it does not certify storage cleanup.

Loader read failure can modify destination bytes without advancing progress; retry repeats that whole step. CLOSE/END/RELEASE errors are ignored. XMEM store release can discard metadata despite `xfree` refusal. Native adapter close discards its slot even on failure; seek accepts any nonnegative returned position. Native swap names truncate and can collide, especially short extensions.

Compaction suppresses negative iterator termination. A zero short read in sealed copy can abort yet return zero, allowing the outer swap; nonzero short results remain positive. Remaining lengths narrowed before the 512-byte clamp can become zero at 65536 multiples; zero-count host writes can leave zero-fill loops without progress. Final recovery unlink can fail after replacement; attempted recovery rename failure is ignored. These branches prevent unconditional complete-copy/crash-safe claims.

## Container and target capacities

Record/name capacities are format limits; RAM/XMEM caches and signed target counts impose tighter runtime limits. Full overlap verification uses a 4096-record bitmap window in shared scratch plus a separate record cache. xget caps returned bytes by caller max and 32767. No universal catalog scale, atomic-compaction or throughput guarantee follows from format maxima.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Layout](../user/sdk/kres/src/kres_layout.h), [records](../user/sdk/kres/src/kres_records.c), [verify](../user/sdk/kres/src/kres_verify.c) | Binary and structural admission |
| [Read](../user/sdk/kres/src/kres_read.c), [mutation](../user/sdk/kres/src/kres_mut.c) | Resource cursors, working catalog and commit |
| [Load](../user/sdk/kres/src/kres_load.c), [XMEM windows](../user/sdk/kres/konaos/kres_xmem.c) | Step progress and prepared/active views |
| [Native adapter](../user/sdk/kres/konaos/kres_adapter.c), [mutable adapter](../user/sdk/kres/konaos/kres_adapter_mut.c) | FILE slots and filesystem names |
| [XMEM catalog](../user/sdk/kres/konaos/kres_cache_xmem.c), [sealed cache](../user/sdk/kres/src/kres_catalog.c) | Storage growth and lookup publication |
| [Builder](../user/sdk/kres/src/kres_build.c), [compaction](../user/sdk/kres/src/kres_compact.c) | Ordered output and file replacement |
| [Host CLI/adapter](../tools/kres/main.c) | Host callbacks and command dispatch |

## Further reading

[Files/readers](filesystem.md) · [SDK](sdk.md) · [Memory/views](memory.md) · [Graphics](gfx-sdk.md) · [Audio](snd-sdk.md)
