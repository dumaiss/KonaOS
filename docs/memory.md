# Memory, mappings and ownership

## Address translation

The useful way to think about memory on the Zephyr-80 is to separate three questions that are often interchangeable on a machine with a flat address space: **which bytes exist, who owns them, and which addresses currently expose them?** A Z80 instruction contains, or computes, a sixteen-bit logical address. It does not carry the identity of the physical storage to which that address refers. KonaOS must therefore manage the relationship between a running computation and its current mapping as carefully as it manages allocations.

The operating system does not attempt to make the full physical address space look like one contiguous C heap. Ordinary instructions operate on the visible 64 KiB. Storage beyond that view is reached either by copying data or by temporarily substituting pages into selected logical regions. The system uses the same hardware mechanism to reach ROM, switch between the nucleus and an application, expose resident drivers and overlay parts of a program. Those uses have different lifetimes and constraints, despite being implemented with the same mapper.

This chapter follows that mechanism from the hardware upwards. The [execution overview](architecture.md#5-from-shell-to-child-and-back) explains the process lifecycle; the [ABI](abi.md) defines the callable interfaces. Here the concern is what those operations mean for memory visibility and why their ordering matters.

## Physical pages and contexts

A Z80 logical address has eight 8 KiB regions. The DAT has sixteen slots arranged as two eight-entry contexts: system and working. With mapping enabled, `physical = (page << 13) | (logical & 1FFFh)`. The crossing code selects a context using either the fixed value zero (system) or the physical page number of the working context’s page zero; this identity does not carry a full page map.

| Physical pages | Physical byte addresses | Backing | Capacity |
|---|---|---|---|
| `00h–3Fh` | `000000h–07FFFFh` | ROM | 512 KiB |
| `40h–7Fh` | `080000h–0FFFFFh` | Absent PMA | 512 KiB address range |
| `80h–FFh` | `100000h–1FFFFFh` | SRAM | 1 MiB |

ROM has no writable RAM shadow. PMA selects no device: hardware read values are unspecified; the simulator contract is `FFh` reads and ignored writes, with strict diagnostics for unexpected access. Strict access detection belongs to validation, not a hardware exception or application capability. MAME models the same three regions; its debugger names PMA explicitly and its physical SRAM share begins at `100000h`. System entry 7 and working entry 15 both map common SRAM page `FFh`.

All eligible SRAM pages form one pool. A page's high bit or value does not change its supported allocation, placement, mapping or copy roles. Nucleus/driver reservations and logical-layout constraints still apply. SRAM's end-exclusive page value is `100h`, so range arithmetic must be wider than a page byte.

### Translating an address

The LS612 selects a page number using the logical region and the selected context. The offset within the page passes through unchanged. Neither context is a second CPU address space executing in parallel; the processor uses one set of entries at a time. Programming an inactive context prepares a future mapping, whereas changing an active entry changes the interpretation of addresses immediately.

```mermaid
flowchart TB
    subgraph Logical["Logical address: 16 bits"]
        Region["Region: bits 15:13"]
        Offset["Byte offset: bits 12:0"]
    end
    Context["Selected context: system or working"] --> DAT["DAT slot"]
    Region --> DAT
    DAT --> Page["Physical page: bits 20:13"]
    Page --> Physical["Physical address: 21 bits"]
    Offset -->|Unchanged| Physical
    Physical --> Memory["Physical memory"]
```

```mermaid
flowchart TB
    subgraph Space["Physical address space: 2 MiB, high to low"]
        Common["1FE000h–1FFFFFh: SRAM page FFh, common"]
        Owned["10E000h–1FDFFFh: SRAM pages 87h–FEh
Owner-managed pool, including boot and manager reservations"]
        Nucleus["100000h–10DFFFh: SRAM pages 80h–86h
System page zero, fixed nucleus and two policy groups"]
        PMA["80000h–FFFFFh: absent PMA pages 40h–7Fh"]
        ROM["00000h–7FFFFh: ROM pages 00h–3Fh
Bootstrap, nucleus and recovery store"]
        Common ~~~ Owned ~~~ Nucleus ~~~ PMA ~~~ ROM
    end
    classDef address text-align:left;
    class Common,Owned,Nucleus,PMA,ROM address;
```

For example, logical address `6123h` selects region 3 with offset `0123h`. When system entry 3 contains `83h`, the physical address is `106123h`. If the entry instead contains `85h`, exactly the same logical address reaches `10A123h`. Nothing changes in the instruction that accesses the address. This is what makes it possible for separately linked CODE groups to occupy the same logical range.

The converse is equally important: two consecutive logical regions can select completely unrelated physical pages. Arithmetic on a logical pointer remains meaningful within a visible range, but one cannot use that arithmetic to infer physical contiguity. A transfer that crosses the end of an 8 KiB page must consult the next page of the appropriate mapping or object.

### Why there is common memory

A context change does not suspend the CPU. After the instruction selecting the new context, the CPU fetches the next instruction at its current PC. A routine that changes mappings must be able to continue executing at that address, and any stack or data it needs must remain reachable as well.

By mapping physical page `FFh` in the highest region of both contexts, KonaOS creates a place for code and state that survive a complete change of context. The common page is not a privileged protection region. A trusted program can address it, and the mapper does not enforce a distinction between kernel and application mode. Its purpose is continuity of execution, not isolation.

Page zero solves a different problem. The Z80 enters RST and NMI handlers at fixed low addresses, irrespective of the active DAT. Every executable page-zero image needs the appropriate low stubs so that those entries can transfer control to their common destinations. Sharing the high page alone would not be sufficient: the CPU must first reach it from the correct low vector.

## System windows

| System entry | Logical extent | Role |
|---|---|---|
| 0 | `0000h–1FFFh` | System page zero `80h`, lent to the caller's page zero for an `RST 30h` crossing; a channel call lends nothing |
| 1–2 | `2000h–5FFFh` | Fixed nucleus pages `81h–82h`; never remapped |
| 3–4 | `6000h–9FFFh` | Prepared nucleus or driver CODE pair |
| 5 | `A000h–BFFFh` | Process records at home, primary driver DATA or source copy window |
| 6 | `C000h–DFFFh` | Metadata, namespace borrow, secondary driver DATA or destination copy window |
| 7 | `E000h–FFFFh` | Common page `FFh`; never remapped |

Bootstrap reserves system page zero (`80h`), fixed nucleus (`81h–82h`), the VFS, service and loader groups (`83h–88h`), manager DATA (`89h`) and CODE (`B2h–B3h`), and common (`FFh`). The same checked reserve list covers prepared driver CODE, canonical DATA and associated font and cache backing. These pages stay owned by the nucleus while the allocator serves process pages and dynamic objects from the free pool. Process exit releases its objects and primary pages.

### Checked nucleus placement

The kernel placement class `nucleus` is backed by system DAT entries 1–2.
The placement check requires that backing in every declared system state.
Working entries 9–10 still select application backing.
A root in the working bank enters common memory and selects system before
fetching nucleus code. Common page `FFh` stays present in entries 7 and 15.

The checked native link covers the declared boot, system, working, manager,
peer, copy and IRQ states. It binds the bootstrap table to the linked manager
CODE and DATA6 storage. Copy and IRQ may replace their declared apertures.
Application loading and views can change the application's working slots
under the application's admitted map. System remaps preserve those slots.
For declaration syntax and the replay commands, see
[development](development.md#declare-and-check-kernel-placement).

### The system context is a working environment, not a permanent flat kernel

The system entries are best understood as windows with distinct responsibilities. Entries 1 and 2 supply the stable nucleus while the remaining usable entries are reused. In particular, the space needed to execute a driver overlaps the space needed by movable nucleus CODE and copy operations. The layout is intentional: these activities need not all have their entire code and data visible at once.

| Logical range | System: prepared CODE | System: driver call | Working: process |
|---|---|---|---|
| `E000h–FFFFh` | Common page `FFh` | Common page `FFh` | Common page `FFh` |
| `C000h–DFFFh` | Destination window | Driver hot page | Primary / zone |
| `A000h–BFFFh` | Source window | Driver hot page | Primary / zone |
| `8000h–9FFFh` | Prepared CODE, upper | Driver hot page | Primary / zone |
| `6000h–7FFFh` | Prepared CODE, lower | Driver hot page | Primary / zone |
| `4000h–5FFFh` | Fixed nucleus and stacks | Fixed nucleus and stacks | Primary / zone |
| `2000h–3FFFh` | Fixed nucleus | Fixed nucleus | Primary / zone |
| `0000h–1FFFh` | System or lent page zero | System page zero | Process page zero |

The fixed nucleus is fixed **within the system context**. It is not automatically visible in a process context. The common page is the only high region guaranteed to retain its physical identity across both contexts. The distinction matters when designing a gate: common code can initiate a context switch, after which fixed system code can manipulate the other system entries safely.

Driver dispatch uses CODE slots 3–4 and DATA slots 5–6. Nested calls restore their exact predecessors. An outer program call may leave slots 3, 4 and 6 cached. It must restore slot 5 to the process page before a gate exit or scheduling decision can read an owner record. A preserving copy restores its own displaced entries.

### Ownership and reachability are independent

The page allocator accounts for physical SRAM, not the currently selected logical map. A suspended parent's pages do not become free when a child is running. The driver keeps its physical pages when the system selects a different CODE group. Likewise, temporarily displaying a process object in a copy window does not transfer its ownership to the nucleus.

The reserved nucleus pages cannot be allocated to a process. A process holds one page for each of its seven primary entries outside zones and may own additional lists of pages through XMEM objects. Process exit is an ownership operation, not merely a mapping operation: the kernel must retire the records that refer to those pages before returning them to the allocator. Otherwise a valid-looking mapping descriptor could expose pages already reassigned to another object.

## Object and view admission

[XMEM ABI](../abi/kos/xmem.h), [SDK XMEM](../user/sdk/include/kos/xmem.h) and [segment API](../user/sdk/include/kos/seg.h) define caller contracts. Byte-counted and page-unit allocations have different admission limits. Capacity is rounded to pages and contents are undefined until written.

Each process has 32 local object slots for segments, runtime storage and acquired pages. On first demand the manager attaches an 832-byte table of 32 records, each 26 bytes. Nine tables fit on one 8 KiB page, so at most four backing pages cover all 32 process slots. The manager releases an empty table and returns the page when the last table leaves. Generation history survives reclamation in manager DATA. The caller's process record at DATA5 selects the table. Transferring one record through the kernel stack lets the manager borrow DATA6 and restore the previous mapping before accessing its directory again.

A 256-byte slice per process holds sixteen 12-byte prepared views and sixteen three-byte CODE activations. RST 28h borrows DATA6 for that slice and restores its previous value on return. A DATA descriptor is prepared over an object/zone range without changing DAT entries. Open/close/replace acts through RST 28h. A loader CODE descriptor is pinned metadata; each ENTER creates a separate activation cookie, and LEAVE restores predecessor/home mapping. View ids, object handles and cookies use wrapping generations and are not indefinitely unique.

The syscall and channel gates preserve the caller's exact map, including open views. A channel call's buffer is resolved against the working entries when the call is captured. Pointers into hidden zone pages are valid only during their activation; stored pointers do not pin a mapping.

### Allocating storage versus displaying storage

An object is useful even when none of its pages is directly addressable by the application. Consider a program that loads a collection of image assets. It can allocate an object large enough for several pages, fill it through the copy interface and retain only the handle in its permanent data. No new logical address is required for each asset. When the program needs to inspect or send part of the object to a device, it can copy a range into ordinary memory or display that range through a DATA zone.

The latter mechanism involves three independent resources:

* The object owns the physical pages and establishes the valid byte extent.
* The zone reserves a contiguous run of logical entries in the executable's layout. It takes no memory: while the zone is closed, its entries show ROM page `3Fh`.
* A prepared view records which part of the object should occupy the zone. Preparing it does not alter any hardware entry.

This separation allows the application to pay allocation and preparation costs separately from mapping changes. Opening a prepared view makes its pages visible; closing it restores the predecessor or home mapping. Replacing the top changes the visible object without adding another nested level. A numerical pointer into the zone is therefore a temporary address, not a stable reference to an object's storage.

```mermaid
flowchart TB
    ObjectA["Object A: pages A0, A1, …"] --> PrepareA["Prepare view A"]
    ObjectB["Object B: pages B0, B1, …"] --> PrepareB["Prepare view B"]
    PrepareA -.->|Used by OPEN A| ActiveA
    PrepareB -.->|Used by OPEN B| ActiveB
    subgraph Zone["DATA zone: visible backing over time"]
        Home["Home: H0, H1"] -->|OPEN A| ActiveA["View A: A0, A1"]
        ActiveA -->|OPEN B| ActiveB["View B: B0, B1"]
        ActiveB -->|CLOSE B| RestoredA["View A restored: A0, A1"]
        RestoredA -->|CLOSE A| RestoredHome["Home restored: H0, H1"]
    end
```

For instance, a decoder may open a DATA view for its input and pass the resulting pointer to a routine that consumes it. The pointer may be handed down through ordinary near calls while the view is active. It must not be saved for use after CLOSE or REPLACE. Nor does a prepared view make an object immune to release: the free operation checks for open references and invalidates prepared references when release is permitted.

### Whole-page publication

The serialized [XMEM manager](../kernel/syscall/xmem.c) can associate an initialized 8 KiB byte-mode runtime object with a name, so that other processes can acquire the same physical page. The source keeps its handle and any open views. The publication records the physical page directly. Publishing consumes no additional object slot or payload page. Initialization of **every byte** belongs to the publisher because a DATA mapping exposes the entire page. Programs reach the operation through [XMEM_NAME](abi.md#publication-request) or the SDK's `xpublish`, `xopen` and `xwithdraw` ([kos/xmem.h](../user/sdk/include/kos/xmem.h)). All three operations give EBUSY in an event handler.

A name disappears when its publisher withdraws it, frees the source or exits. Discovery can therefore end without notice to a client, whose acquisitions stay usable. A client that finds no name cannot tell whether a publisher has not started or has gone. Handles belong to one process. A child does not inherit its parent's acquisitions and opens the name itself. Names and handles can be reused.

Every process that opens the name can read and write the whole page. Publication carries no permission, locking or ordering rule, so cooperating programs agree on the record format and on who writes. If a publisher fails partway through an update, the kernel keeps the page for its other holders but promises nothing about the contents.

Manager DATA holds sixteen 14-byte publications. Each carries an eight-byte folded key, physical page, epoch, source owner and local identity, and a 16-bit total. A second array holds one compact acquisition link for each process and publication. The process record holds the matching sixteen acquisition counters. A first open consumes one local object row. Repeating the open returns the same live handle and increases the local count up to 255. Each successful open requires one successful release. After final local release, opening the same name creates a fresh local identity. A generation can eventually wrap.

The allocator changes the original process tag to a retained tag selected by publication slot. Withdrawal removes discovery. Releasing the source also removes discovery and leaves outstanding acquisitions intact. A withdrawn name can designate another page immediately, but the original slot and any surviving source binding remain occupied until the last acquisition drains. Publishing that source again before then gives `EBUSY`. The last release of a withdrawn publication returns the page to a surviving source or credits it once to the free pool if the source has gone. Bound sources and acquired pages are ineligible for personality takeover.

A nonfinal local release leaves the caller's views intact. The final local release refuses any open local view with `EBUSY` and otherwise invalidates the caller's prepared descriptors before backing can be returned. A refusal consumes no acquisition. Other processes keep their descriptors, including open views saved across EXEC. Exit abandons the departing process's views and drains its counts. Before committing a change, the manager verifies the generation-bearing links, row roles, page identity and allocator tag. A broken custody invariant during mandatory cleanup stops the kernel before it can sweep the PID's pages or reuse the process slot.

### Executable views

A CODE segment adds a further requirement: restoring the bytes that contain the caller's instructions. Suppose segment A calls segment B, both linked for the same zone. If code in A simply selected B and attempted to execute its next instruction, the next fetch would already refer to B. A conventional return to A would be equally unsafe.

Permanent veneers provide a stable departure and arrival point. The call enters a loader-prepared CODE descriptor through the mapping gate, receives an activation cookie and transfers to the callee. The return travels through permanent code, which leaves the activation and restores the previous mapping before control returns to the caller. Even repeated entry into the same CODE descriptor needs a distinct activation record: the descriptor identifies a segment, while an activation identifies a particular outstanding invocation and its predecessor.

```mermaid
sequenceDiagram
    participant Permanent as Permanent veneers and return paths
    participant Zone as CODE zone
    Permanent->>Zone: ENTER A, then execute A
    Zone->>Permanent: A calls B through a permanent veneer
    Permanent->>Zone: ENTER B, then execute B
    Zone->>Permanent: B returns to permanent code
    Permanent->>Permanent: LEAVE B and restore A
    Permanent->>Zone: Resume A
    Zone->>Permanent: A returns to permanent code
    Permanent->>Permanent: LEAVE A and restore home
```

The permanent stack is crucial here. Return addresses and arguments must remain accessible while either segment is visible. Code required to complete the crossing must also remain permanent, including the veneers themselves. A saved function pointer into a CODE zone is not a substitute for an activation. See the [EXE format](exe-format.md) and [SDK](sdk.md) for the link and call contracts.

### Native system views

The native system runtime keeps prepared view records and activation frames
in fixed memory. The manager owns a separate management DATA page and runs
through a fixed gate that maps its prepared CODE and DATA6 bindings. An
ordinary native OPEN, CLOSE, ENTER or LEAVE uses the prepared records
directly and can run when the manager's pages are absent.

The separate system XMEM table starts at logical index 32. Their row PID is zero. The native view identity is
`7Fh`, and the page allocator records system ownership with tag `80h`.
Publication allocator tags occupy `40h–4Fh`. The
[generated native layout](../kernel/memory/view_layout.json) defines six
CODE frames, two DATA5 frames, three DATA6 frames, eleven pinned and two
mutable views, and thirteen boot object slots with two mutable slots. The
shipped composition uses ten pinned views and two standalone bulk object
rows. The extra pinned slot admits a further CODE provider in a composition
that keeps all shipped services.

The manager validates the request extent in nucleus entries 1–2 and the
return word against its linked foreground stack before mapping. Its
replacement path stages new backing, copies the preserved prefix and any
header or ROM append, and prepares a descriptor. It verifies the expected
owner and tests that the old object can be retired before publishing.
An open or obscured referring view can prevent retirement. On refusal
the old owner and backing remain live. The fixed gate restores CODE
before DATA6 and returns through the caller's stable stack. Copy wrappers
restore entries 5–6 before resuming a displaced private stack.

The [native boot initializer](../kernel/memory/view_boot.asm) runs from the boot CODE object with its metadata page visible. It initializes
the pools, takes the exact selected allocator reservation, and captures home
backing before publishing readiness. The loader then admits device
publications against the selected CODE, DATA and bulk backing.

## Working images and stack reservations

Each process has an eight-byte home image: seven primary pages and common. Up to four disjoint zones cover runs of logical pages 1–6. The entry, permanent stack and permanently needed code/data stay outside zones. A page under a zone has no memory of its own: its home entry names ROM page `3Fh` (`KOS_DAT_ABSENT`), so the loader reserves only the pages outside zones.

A closed zone must not be used as storage. Reads there return ROM bytes and writes are lost. They cannot alter the flash, because its unlock writes need address bits that no address of page `3Fh` has. A system or channel call whose buffer touches such a page is refused with `KOS_EINVAL` and transfers nothing. The same holds for the pages of an open zone beyond the end of a short object.

**A program that runs into a closed zone ends** with status 12 (`EFAULT`). The bytes there are `FFh`, which is `RST 38h`, and every program has a short routine at `0038h` of its page zero that ends it. This catches jumps, not reads and writes. A jump into empty RAM meets zeros and is not caught.

The addresses below locate the reserved state and stacks. [DAT write ordering](#dat-write-ordering) explains the mapping state; [Reachability during interruptions](#reachability-during-interruptions) explains the RT vector and interrupt paths.

| Reservation | Extent/size |
|---|---|
| Fixed code/data | `2000h–5CFFh` |
| Driver stack | `5D00h–5EFFh`, 512 bytes |
| ISR stack | `5F00h–5FFFh`, 256 bytes |
| Prepared CODE window | `6000h–9FFFh`, 16 KiB per group |
| Common packed code/data | `E000h–EBFFh`, 3072 bytes |
| RT vector / idle target | `EF08h` / `EF0Bh` (idle `RETN`) |
| DAT system/working mirrors | `EF10h` / `EF18h`, eight bytes each |
| DAT control/cache | `EF20h`: control-register mirror; `EF21h`: pointer identifying the cached eight-byte working image |
| Screen place | `EF40h–EF7Fh`: [text programs below the menu bar](devices.md#text-programs-below-the-menu-bar) |
| RT owner region | `F000h–FCFFh` |
| IM2 table / FF guard | `FD00h–FDFFh` / `FE00h` |
| IRQ transition state/stack | `FE01h–FE07h` / `FE08h–FE87h` |
| Common boot/runtime stack | `FE88h–FFFFh`, initial SP `0000h` |

The common syscall gate reserves 384 bytes inside the packed run. RST 28h uses a separate eight-byte common mapping stack for the transition. Reservations are not measured complete-call or NMI nesting maxima.

### The home image is not necessarily the interrupted image

Each process has a default map, but a syscall or interrupt may arrive after the process has changed one or more zone entries. The map that must be restored is the map in use at the time of the crossing, not merely the process's home image. Otherwise an application could return from a perfectly ordinary file operation to discover that the object it had opened is no longer visible, or that its return address lies in the wrong CODE segment.

The working-image cache is an optimization for cases in which the hardware already holds the required image. It is not a replacement for the actual eight-entry map. A cached identity must stop being usable as soon as the working entries are partially changed. When no views or activations remain, the home mapping can once again be identified as such. This avoids needless reloads without weakening the return contract.

## Changing visibility

The bootstrap copies declared ROM-backed pages and constructs low stubs before selecting the final SRAM maps and establishing SP. Normal runtime gates select a prepared CODE group, admit the stack and required DATA, and restore the captured predecessor before returning. Same-group calls can use near transfers when the caller supplies the callee's DATA mapping.

### DAT write ordering

Before a partial or zone update, the mapper invalidates the cached working-image identity. Each DAT entry write stores the full-byte software mirror before executing `OUT (C),A` with B bit 7 clear; B is selected independently of the page byte. `0F0Fh` writes entry 15; `800Fh` writes control. Each hardware write follows the mirror store. The [mirror transition](#the-mirror-describes-intent-before-completion) below shows why these steps cannot be treated as one atomic operation.

The cache identifies a complete eight-entry working image. Its identity is published only after a complete image load or a return to the home mapping with no active zones. A partial update must not leave an old complete-image identity usable.

Early stackless ROM boot is the exception to mirror storage: SRAM is not yet available. Final common setup rewrites all sixteen mirrors.

### Zone and activation stacks

DATA zone tops and CODE activation tops form predecessor stacks. A refused REPLACE restores its provisional top.

Event scope forbids CODE activation and closing pre-handler DATA views.
Event return closes contiguous handler DATA views while preserving interrupted
views and CODE activations. When all zone tops are empty, the caller already
uses home pages. Event return skips the serialized view cleanup and retains
its existing prepared descriptors and ownership.

Process launch, process exit and event return require foreground system
activations, DATA openings and captured system continuations to have settled.
The launcher checks before publishing a child and before its final entry.
During [loading](exe-format.md#admission-and-loading), the first primary
page temporarily holds eight validated segment rows at `0100h–017Fh`,
eight page lists at `0180h–01BFh`, a loop in `01C0h–01CFh` and a 48-byte
stack at `01D0h–01FFh`. The final system call abandons that stack before
overwriting the prefix. The child retains its cursor and source in its
own process record. Bytes 220–252 contain the loader state and terminal
failure tag. Index zero selects the primary, indices 1 through the segment
count select rows, and the next index selects the final prefix. The byte
named `load_phase` at offset 250 is reserved and unused. A reserved CODE view has a live generation with OPEN
and CODE clear until the final transfer succeeds. During the working-bank switch the shared gate stack remains writable
for NMI until the child stack is installed.

### Free and teardown ordering

Individual free requires a runtime object. Loader segments refuse individual free with `EINVAL` and are released at process exit.

For a runtime object, any open referring view produces `EBUSY` before prepared descriptors are invalidated. Process exit invalidates activations and views before releasing object pages.

### Raw copy primitives

Raw copies map fixed windows, split at page boundaries and leave ordinary window mappings changed. Driver copies use private fixed scratch and stack, saving and restoring the windows before restoring caller SP. The [copy-window example](#copy-windows-accessing-two-physical-pages-without-moving-the-cpu) below shows how the two windows select source and destination independently.

The private nine-byte raw request carries separate source-direct, source-zero and destination-direct flags. Its two page bytes remain unsigned physical page identities, including `80h` and `FFh`; neither page value is a copy-operation sentinel. Page-list wrappers choose the operation kind explicitly and retain the existing chunking/windows. This representation is private to the nucleus and does not change executable records or the SDK/public ABI.

Raw in-page chunk primitives require nonzero lengths and their documented bounds. Zero-fill with length zero underflows; the page-list wrappers explicitly accept zero.

### Native manager calls

The XMEM dispatcher and process teardown use the same fixed manager gate.
The caller holds the system bank and a stable request, with its stack in the
admitted foreground or common syscall reservation. The gate opens the manager's
metadata view at entry 6, enters its CODE view at entries 3–4 and invokes one
serialized operation. It restores the predecessor CODE before the predecessor
DATA and returns on the same stack. The nucleus pages at entries 1–2 remain
visible throughout the crossing.

Diagnostic and RT service share a CODE-only binding. The service preserves
the caller page-zero window and publishes normal syscall results. Boot and
process teardown also use this gate for RT setup and owner cleanup.

[Kernel placement](development.md#declare-and-check-kernel-placement) describes how the build
binds these views to the linked manager and metadata contributions. Other
movable service routes and the driver binding are separately checked before
the production image can be packed.

### Copy windows: accessing two physical pages without moving the CPU

A copy between objects need not expose either object in the process's address space. In the system context the source window at `A000h` and destination window at `C000h` can each select a page independently. The copying instructions execute outside the windows.

```mermaid
flowchart LR
    Source["Physical source page S"] --> SourceWindow["System entry 5
A000h–BFFFh"]
    SourceWindow -->|Byte transfer| DestinationWindow["System entry 6
C000h–DFFFh"]
    DestinationWindow --> Destination["Physical destination page D"]
    Execution["Fixed/common execution remains visible"] -.->|Performs copy| SourceWindow
    classDef address text-align:left;
    class SourceWindow,DestinationWindow address;
```

For a transfer of N bytes at offsets s and d inside their respective pages, the next chunk is the minimum of N, `2000h - s` and `2000h - d`. After that chunk the exhausted side advances independently to its next physical page. A physical page list, rather than an incremented physical page number, supplies the new entry. This rule accommodates noncontiguous allocations and different offsets on the two sides.

A driver-facing copy uses the fixed copy stack before entries 5–6 are replaced. It restores both entries before it restores the caller SP and returns. Raw copy primitives borrow the same windows and rely on their caller to supply the preserving boundary.

The channel copy services (`kos_copy_in`, `kos_copy_out`) borrow one window instead of two: entry 6, or entry 5 when the provider's range lies at `C000h` and above. For each caller page the buffer touches they save the window's mirror, map the captured caller page, move the bytes and map the saved page back, two entry writes per page. Copy refuses a provider range that crosses the borrowed window or a stack whose next pushed byte lies in that window. The separate borrow service requires the caller to keep its stack outside the borrowed window.

### Example: streaming a range that starts mid-page

Suppose a two-page DATA zone begins at 8000h and an object range begins at offset 2100h. The first zone entry takes object page 1 and the returned address is 8100h. If enough object bytes remain, a requested 4000h bytes still clips to 3F00h at the end of the zone. The caller advances by the returned span, closes the view, and prepares the next range. Where a zone extends past the object's final page, the remaining entries use home backing. That padding supplies no additional object capacity.

Byte-counted runtime allocation admits up to 56 KiB. Page-unit allocation admits up to sixteen 8 KiB pages. The object table, free SRAM, sixteen prepared-view slots and sixteen activation slots impose independent limits. An unbound loader DATA object can be read by offset without reserving a zone for its whole size. For a bounded copy between views, resolve both logical extents while the caller's actual page list is available. Advance each side independently to its next physical page boundary.

## Reachability during interruptions

Every remap must preserve execution, referenced data and SP. The CPU has already pushed the RST return PC; syscall gate code saves caller SP without further pushes, selects its common stack before system context, and restores caller mapping before foreground SP. View entry saves IFF on the permanent stack. Its fixed mapping body performs no stack operations. The return path selects the working bank and restores SP before recovering IFF and forming A and carry. The enabled leg ends in adjacent EI and RET, making the caller the first interruptible PC. The eight-byte mapper and eighteen-byte copy stacks retain their separate bounds.

Process initialization claims and clears four nucleus pages after boot reservation. The first holds 32 aligned [process records](../kernel/memory/view_layout.h) of 256 bytes. Each starts with 49 switch bytes and includes policy, identity, sixteen four-byte channels, shared acquisition counts, event bindings and the private table location. The second page holds 128 bytes each for CWD and executable origin per slot. The third holds local views and activations. The fourth holds the channel reference words. With 24 pages reserved at boot, 100 of the 128 SRAM pages remain before process payloads and object tables. Fourteen simultaneous seven-page images are an upper bound. Additional allocations can lower it.

A waiting caller keeps its return PC and AF on its own stack. The remaining register words go directly from the transition frame to the process record. Waiting consumes no permanent gate-stack space.

The process record holds separate four-byte notification and callback counters. Callback selection advances the delivery count with interrupts masked while the binding is already mapped. The IRQ post path can run with driver DATA5 selected. It uses four fixed eligibility bytes and a wake flag without dereferencing a process record. A readiness probe runs only after provider and copy frames have unwound. It temporarily selects the shared driver DATA5 page, samples the requested routes and restores the exact previous page before policy can inspect a record again.

A pointer into a movable group stays valid only while that group remains mapped. The ROMFS gate captures writable page backing for destinations in displaced windows before selecting reader CODE. Directory metadata and names use stable stack buffers and return to the caller's original mapping before publication. A channel call validates and captures its buffer in fixed nucleus code, reading only the working mirror, before endpoint dispatch. The request slot lives in fixed memory for the synchronous call.

The IRQ executive saves foreground and alternate register state, runs nonnested dispatch on the fixed ISR stack, restores mapping/SP, and ends the ordinary enabled path with adjacent EI/RETI. NMI at `0066h` forwards to common `EF08h`; its CPU-pushed PC uses the interrupted stack. The fixed NMI forwarding path does not remap; registered owner handlers must not remap and must meet their register/RETN contract. Address-only admission does not enforce those instructions.

Mirror-before-OUT creates a short interval in which the mirror describes an impending write. Forced-copy mapping cannot use mirror equality alone to skip that hardware write. Copy windows and scratch are foreground, nonreentrant resources, absent from IRQ paths.

Event handler frames occupy 22 bytes of permanent process stack, with handler stack growth below them. Pending/missed counters saturate. RT registration validates address range, not handler instructions, stack usage or clock ownership.

### The mirror describes intent before completion

The mapper's software mirror is a record used by the crossing machinery to reconstruct mappings. A mapper update first records the new entry in common memory and then performs the OUT that programs the DAT. These are distinct instructions. Disabling maskable interrupts can exclude an ordinary IRQ during the transition, but cannot exclude a real-time NMI.

Consider a window whose old physical page is P and whose new page is Q:

```mermaid
flowchart TB
    Before["Before update
Mirror: P · Hardware: P"]
    Stored["After storing the new mirror
Mirror: Q · Hardware: P"]
    NMI["Possible NMI
Mirror: Q · Hardware: P
Preserve the map; do not assume Q is visible"]
    Complete["After OUT to mapper
Mirror: Q · Hardware: Q"]
    Before -->|Store Q in mirror| Stored
    Stored -->|OUT Q to mapper| Complete
    Stored -.->|If interrupted| NMI
    NMI -->|Resume and execute the outstanding OUT| Complete
```

At the middle point the mirror is ahead of the hardware. NMI forwarding and the registered handler must not modify the map or assume the transient window contains Q. When the interrupted routine resumes it must still execute the outstanding OUT, even though the mirror already equals the requested page. Treating mirror equality as proof that a hardware write is unnecessary would leave the two representations permanently inconsistent.

The broader invariant is not that every software mirror and hardware entry agrees at every instruction. It is that transition code maintains the documented order, interrupt paths tolerate the permitted intermediate state, and the completed operation has an accurate representation. The bootstrap's early exception exists because the common SRAM mirror does not yet exist.

### Stacks, IRQs and NMI

Saving a stack pointer is different from preserving the stack itself. Its numeric value might still be valid after a remap while the bytes underneath it are completely different. On a syscall the RST instruction has already put a return address on the caller's stack. The common gate changes to its own stack before selecting system context, and restores the caller's map before restoring the caller SP. The process stack therefore remains intact even when its logical location is occupied by nucleus or driver memory.

The maskable IRQ executive similarly uses a shared transition area and fixed ISR stack. It may have interrupted a process, a kernel routine or a driver; returning to the right context alone is not sufficient if the individual entries have changed. It restores the interrupted mapping and stack as part of the return.

NMI is different. The hardware pushes its return PC onto whichever stack is active before entering the low NMI vector. The forwarding route is common and does not change mapping. A handler has to be reachable without choosing a different context, must obey its register and stack contract, and cannot borrow a foreground copy window. The compact stack used by the view transition is a particularly important example: it is not space for an ordinary call chain. These are software invariants on a trusted machine; range checks on a handler address cannot prove that its instructions obey them.

Deferred events are not IRQ handlers. They execute as part of application return and can use the permanent process stack. Their saved frame and scoped view restrictions let the application resume its interrupted computation without inadvertently discarding the mappings that computation needed.

## Refusals and unsafe inputs

Exhaustion is reported at the owning allocator/view/activation boundary; it does not imply all earlier output was undone. Invalid EVENT_RETURN returns `EINVAL`. The prepared service gate refuses an inadmissible stack or exhausted CODE activation depth before it changes the mapper.

Valid process ids are required by the allocator: its `pid+1` byte owner encoding maps unsupported pid 255 to FREE, so allocation/release bookkeeping is unsafe for that value. Ordinary process ids and the reserved nucleus owner avoid it. Separately, pid 0 is allocatable but event rows use raw owner 0 as FREE; a pid-0 subscription can be free-looking and undeliverable.

RT route release resets vector/owner but does not itself stop the IOC clock. Teardown and personality takeover attempt provider cleanup without guaranteeing acknowledged hardware shutdown.

## Linked budgets

### Configured limits

The packed common region spans `E000h–EBFFh`, giving it a 3072-byte ceiling in the [memory layout](../platform/zephyr80/private/memory.h). Each driver CODE group has a 16 KiB logical window. Primary and extension DATA each occupy an 8 KiB aperture only when selected. Persistent cache and low extents have independent storage. [Driver state and cache](devices.md#driver-state-and-cache-storage) describes ownership.

The residency checker verifies stack and remap compatibility, fixed nucleus visibility, declared window placements, external DATA references and the packed-common ceiling. Page sizes and stack reservations do not establish universal call-chain timing.

### Per-image usage

Use the [placement checker](../tools/kernelplace.py) receipt and the linked map for occupied bytes, padding, common reserve and driver group sizes. Driver selection affects these figures.

The build reports usage and remaining capacity for the selected image; these measurements are not architectural limits.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Page allocator](../kernel/memory/pages.c) | Physical ownership and capacity |
| [DAT operations](../kernel/memory/map_ops.inc), [DAT implementation](../kernel/memory/dat_map.asm) | Mirror/cache programming |
| [Copy primitives](../kernel/memory/page_copy.asm) | Windows, fixed scratch and driver copy stack |
| [View metadata](../kernel/memory/view.c), [view transition](../kernel/memory/view_ops.asm), [XMEM](../kernel/syscall/xmem.c) | Objects, descriptors, activations and cleanup |
| [Native manager gate](../kernel/memory/view_manager.asm) | Prepared management CODE and DATA6 crossing |
| [Syscall gate](../kernel/syscall/entry.asm), [IRQ entry](../kernel/irq/entry.asm), [event return](../kernel/event/event_common.asm) | SP/IFF/context ordering |
| [Placement checker](../tools/kernelplace.py), [image packer](../tools/pack_image.py) | Linked geometry validation |

## Further reading

[OS architecture](architecture.md) · [Boot](boot.md) · [ABI](abi.md) · [EXE](exe-format.md) · [Driver lifecycle](module-format.md) · [Personality takeover](personalities.md) · [Audio RT region](snd-sdk.md)
