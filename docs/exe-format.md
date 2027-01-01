# Executable format

## Image identity

The supported container is KEX2 format 4, ABI 6, board 1. [exe.h](../formats/include/exe.h) owns exact packed fields, constants and offsets. The loader interprets file offsets, logical addresses and page counts separately.

## Placement and load plan

The host links and places permanent code plus named CODE/DATA segments, then packs their payloads. The nucleus validates the complete load plan before allocating a child. Entry/stack stay permanent while logical zones can display segment or object pages. [SDK](sdk.md) explains placement inputs.

## Producer and consumer

[The packer](../tools/exepack.py) encodes/validates containers. [The placer](../tools/exeplace.py) assigns module/callback closure. [The loader](../kernel/process/exec.c) validates bytes, allocates process/objects and copies payload/BSS. [The process layer](../kernel/process/process.c) owns launch/teardown; [views](memory.md#changing-visibility) own activation.

### Reading a container as an execution plan

An executable describes two things that are easy to confuse: the bytes stored in the file and the logical environment in which those bytes will execute. The primary payload is linked for the ordinary application entry region. Its BSS describes additional storage to clear, not additional bytes to read. Segment rows describe independently backed images. A CODE segment is linked for the logical base of its declared zone even though its physical backing will not be known until the loader allocates pages.

```mermaid
flowchart LR
    subgraph File["EXE file"]
        Header["Header"]
        Primary["Primary payload"]
        Table["Segment table"]
        A["Segment A payload"]
        B["Segment B payload"]
    end
    subgraph Process["Running process"]
        Stubs["Low stubs and startup block"]
        Image["Primary image at 0100h"]
        BSS["Primary BSS and permanent stack"]
        Code["Declared CODE zone"]
        Data["Declared DATA zone"]
    end
    Header -->|Loader prepares| Stubs
    Header -->|Loader reserves and initializes| BSS
    Primary -->|Load| Image
    Table -->|Describes zones and backing| Backing
    subgraph Backing["Separately owned segment pages"]
        PagesA["Segment A backing"]
        PagesB["Segment B backing"]
    end
    A -->|Load| PagesA
    B -->|Load| PagesB
    Backing -.->|CODE activation when needed| Code
    Backing -.->|DATA view when needed| Data
```

The arrows into segment backing do not imply that both segments must be visible when the process starts. Their zone associations describe where they may appear. The loader installs their backing and the descriptors necessary to use it; generated SDK code establishes the required CODE activation when a function is called.

Consider a program with two groups of rarely used functions, both linked for the same CODE zone. Their file extents and physical allocations are distinct, although their link bases can be identical. A branch address within one group cannot identify which group is intended by itself. The veneer identifies the segment, establishes the corresponding mapping and restores the predecessor on return. That behavior is why a segment table records more than a list of bytes to append to the primary image.

An unbound DATA blob is different: it supplies owned data but has no declared execution or view address in the image. The application can access it through the extended-memory mechanisms described in [memory](memory.md). It should not interpret the blob's file offset as a runtime pointer.

## Header and segment records

The file contains a 40-byte header, a primary image, a table of 16-byte segment rows and segment payloads located by absolute 32-bit file offsets. The loader validates extents and pairwise payload/table/header disjointness; canonical host output places primary payload, then segment table, then segment payloads. Do not infer general section order beyond validated extents.

Header: `KEX2`, format/ABI/flags/board, header size, segment count/page total, primary image/BSS sizes, entry offset, stack size, segment-table/primary offsets, exact file size, four zone bytes, stack top and zero reserved field. Segment row: ascending id, kind, image/BSS sizes, zone, zero flags, payload offset, link base and zero reserved word. The [header assertions](../formats/include/exe.h) are the byte-layout reference.

CODE rows bind a CODE zone. DATA rows bind a DATA zone or use zone/base zero for an unbound blob. Entry is `0100h + entry_offset`. Internal loader rejection codes belong to `EXE_EXEC_ERR_*`, not the carried errno table.

Fields are packed little-endian. Offsets restart at zero in each row.

### KEX2 header

| Offset | Bytes | Field |
|---:|---:|---|
| 00h | 4 | `magic` |
| 04h | 1 | `format_version` |
| 05h | 1 | `abi_version` |
| 06h | 1 | `flags` |
| 07h | 1 | `board` |
| 08h | 2 | `header_size` |
| 0Ah | 1 | `segment_count` |
| 0Bh | 1 | `total_segment_pages` |
| 0Ch | 2 | `image_size` |
| 0Eh | 2 | `bss_size` |
| 10h | 2 | `entry_offset` |
| 12h | 2 | `stack_size` |
| 14h | 4 | `segment_table_offset` |
| 18h | 4 | `primary_payload_offset` |
| 1Ch | 4 | `file_size` |
| 20h | 4 | `zones` |
| 24h | 2 | `stack_top` |
| 26h | 2 | `reserved` |

### Segment row

| Offset | Bytes | Field |
|---:|---:|---|
| 00h | 1 | `id` |
| 01h | 1 | `kind` |
| 02h | 2 | `image_size` |
| 04h | 2 | `bss_size` |
| 06h | 1 | `zone` |
| 07h | 1 | `flags` |
| 08h | 4 | `payload_offset` |
| 0Ch | 2 | `link_base` |
| 0Eh | 2 | `reserved` |

## Zone and stack geometry

A zone byte encodes first page in bits 0–2, count in 3–5 and DATA/CODE use in 6–7. Use 1 denotes DATA and 2 denotes CODE. An unused zone byte is zero. Active runs lie wholly in pages 1–6 and are disjoint. Neither entry nor any stack byte may lie in a zone. A bound segment links at its zone base and fits its width.

The primary image loads at `0100h`; its BSS follows. The placer puts code and constants before zeroed data, so the image ends early. If only data lies above a zone, the image or BSS spans that zone. Those bytes must be zero, and the loader passes over them: a page under a zone has no memory until a view or an activation shows some there. The stack is `[stack_top-stack_size, stack_top)`, with at least ten declared bytes and top at most `E000h`. The initial trap needs two bytes, an immediate IRQ can push PC and AF, and an overlapping NMI can consume four more. This minimum protects entry only. Provide room for the program, its calls and any callback frames. The loader reserves an 8 KiB page for each of the seven logical pages that no zone covers. A program with three zone pages therefore takes four. Only declared BSS/startup regions are zeroed; unrelated allocation contents are undefined.

## Admission and loading

The loader opens one source file for reading and retains the same object from metadata through the last payload read. START uses the whole file unless KOS_START_EXTENT names a byte base and positive length. The base must fit the physical file, length must fit the bytes remaining after base, and the exclusive end must fit the signed 32-bit seek range. For a bounded source, the EXE's file size field must equal that logical length. All EXE offsets start at the selected base. The loader validates every logical read before adding base to a physical seek. Neighboring file bytes can lie in a provider's read-ahead cache, while delivered payload remains inside the admitted extent.

START checks the header, table and placement before reserving the slot, namespace, routes, the primary pages outside zones, segment objects and CODE descriptors. It writes the vectors, startup data and argument tail, then gives the child the open FILE and validated table. Keep the executable or containing APP unchanged throughout starting. There is no file lock or later comparison.

The child begins in a temporary loop in its own first page. Each private call reads at most 512 bytes or clears at most 2 KiB of BSS. Changing file position takes a separate call. The child loads bytes above the temporary prefix, then segments. It finishes on the common gate stack by clearing the prefix and restoring up to 256 primary bytes, releasing the source and opening the reserved CODE descriptors. The normal entry transition then installs the trap and real stack. A descriptor pin does not activate its zone.

A failed START publishes no identity. A later short read, EOF or I/O failure retires the child through ordinary cleanup. See [WAIT](abi.md#process-operations) for the consumed result. An IOC-FAT load occupies one of the eight open-file slots until completion or cleanup, including while held or parked. Other opens may return `KOS_EMFILE`. Boot uses a whole-file ROMFS entry and routes late read failure to recovery.

## Segment and residency rules

Bit 0 of the header flags, `EXE_FLAG_TEXT`, says that the program never needs the whole display: it writes text through the SDK's console, or has windows on the desktop. The build sets it, the kernel only accepts it, and [the SDK's launchers](devices.md#programs-that-need-the-whole-display) read it. KonaOS before this flag refuses a program that has it. All other flags and the reserved fields are zero. Segment kind 2 denotes DATA and kind 3 denotes CODE. Each segment id ascends from 1; kinds/zone use/link base agree. Segment image+BSS is at most `FFFFh` and a bound row also fits its zone. There are at most eight rows and at most 128 rounded segment pages in the container. Runtime free-page/object/view availability can impose tighter limits.

Permanent handlers and their call/data closure, veneer state and stack cannot be hidden by CODE activation. The loader copies metadata needed across a CODE selection to a stable stack or common state before the crossing.

## Rejection and rollback

The loader rejects an incompatible ABI field before allocation or execution. An ABI 5 image returns EXE_EXEC_ERR_ABI internally, exposed as KOS_EABI (1Ah) at START. Rebuild that program with the matching SDK. Changing only the header byte cannot correct assumptions about resource ownership. Handles are local to the process that obtained them.

Header and table rejection precedes child allocation. On a later reservation failure, the kernel retires the unpublished slot and releases the namespace, inherited handles, views, objects and pages. Until handoff the opener owns the FILE. After handoff the child has the sole release obligation. Completion, load failure and abandonment of a held child all use the same guarded release. A provider error during release is best-effort and does not replace the launch result.

The guarded raw-ROM fixture uses a zero zone plan and bypasses FILE loading. Supported launches use a validated EXE.

## Representable sizes

File offsets/size are 32-bit; target segment sizes/count returns remain constrained by 16-bit representation. Unbound blobs are not inherently limited to 32 KiB: the segment maximum is 65535 bytes including BSS, with nonempty payload admission in the host input path. More than one zone/segment still shares the finite physical page/object pools. Accepted placement reports and linked maps determine actual headroom.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Format header](../formats/include/exe.h) | Packed records, geometry constants and rejection codes |
| [Loader](../kernel/process/exec.c) | Header/row checks, source admission and copy/rollback |
| [Packer](../tools/exepack.py) | Host validation and payload publication |
| [Placer](../tools/exeplace.py), [manifest builder](../tools/exemanifest.py) | Permanent/segment placement and link-derived metadata |
| [veneers](../user/sdk/src/vcall.asm), [banked adapter](../user/sdk/src/bcall.asm) | CODE activation and return |
| [Startup](../user/sdk/src/crt0.asm) | Runtime initialization and exit |

## Further reading

[Memory](memory.md) · [ABI](abi.md) · [SDK placement](sdk.md) · [ROMFS container](romfs-format.md)
