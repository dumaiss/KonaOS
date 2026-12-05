# SDK contracts and native program structure

## Building native programs

A native program starts with a C entry point, a list of source files and a stack reservation. The SDK supplies startup, libraries, placement tools and the EXE packer. Start with a permanent program, then declare zones if code or assets need more backing than fits in the working map. The [development guide](development.md#application-development) and [tutorials](tutorials.md) walk through building and running an example.

## Services available to an application

Applications use typed handles and ordinary files, with optional exclusive graphics/audio/serial paths. Programs can stay permanent or use named CODE/DATA segments and logical zones. Application policy belongs in SDK/application code; the nucleus mediates mapping, process resources and provider calls.

## Libraries and placement tools

| Component | Purpose |
|---|---|
| [Program rule](../mk/kos.mk) | `exe_program`, compiler/link roots, library selection and placement options |
| [Startup](../user/sdk/src/crt0.asm) | Initialize supported runtime state, split raw tail and call main/exit |
| libkos / klibc | Syscall/protocol wrappers, buffers, readers and compact C support |
| libgfx / libsnd | Exclusive device policy and resident/direct hot paths |
| libtui / widgets | Logical text surface and controls |
| libkres | Named resources, adapters, caches and staged loads |
| [SDK packer](../tools/sdkpack.py) | Standalone headers, libraries, tools and rules |

The native placement pipeline links program/library members, derives areas/relocations, classifies permanent/segment closure and emits CODE veneers plus manifests before packing. Explicit pointer-member metadata covers callback tables that ordinary call relocations cannot discover. Module placement is therefore a runtime visibility contract, not just size optimization.

### Build a program against an installed SDK

For a source file `hello.c` in the project directory, set `KOS_SDK_ROOT` to the extracted kit and include its application rule in the Makefile.

```make
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,hello,.,hello.c,STACK=256))
```

Run `make hello`. Inspect `build/user/hello.exe` with the kit's `tools/exepack.py dump` command. The map and placement report show which members linked and which must remain permanent. The standalone kit includes the [text UI manual](tui.md) under its package filename alongside the SDK and EXE references.

## Public interfaces

Include [kos.h](../user/sdk/include/kos.h) and appropriate public SDK headers. The build puts the ABI include root before wrapper headers so quoted `kos/...` references resolve correctly; clients do not include nucleus-private `abi/` paths.

| API family | Public contract |
|---|---|
| Console, key, mouse, joy | [console](../user/sdk/include/kos/console.h), [key](../user/sdk/include/kos/key.h), [mouse](../user/sdk/include/kos/mouse.h), [joy](../user/sdk/include/kos/joy.h) |
| Files/objects/processes | [fs](../user/sdk/include/kos/fs.h), [ipc](../user/sdk/include/kos/ipc.h), [process](../user/sdk/include/kos/process.h) |
| Objects/views/segments | [xmem](../user/sdk/include/kos/xmem.h), [seg](../user/sdk/include/kos/seg.h) |
| Events/timers/RT/serial | [event](../user/sdk/include/kos/event.h), [timer](../user/sdk/include/kos/timer.h), [rt](../user/sdk/include/kos/rt.h), [serial](../user/sdk/include/kos/serial.h) |
| Readers/stream planning | [reader](../user/sdk/include/kos/reader.h), [stream](../user/sdk/include/kos/stream.h) |
| Drawing/audio/resources/TUI | [gfx](../user/sdk/include/kos/gfx.h), [snd](../user/sdk/include/kos/snd.h), [kres](../user/sdk/include/kos/kres.h), [tui](../user/sdk/include/tui.h) |
| Compact C support | [stdio](../user/sdk/include/klibc/stdio.h), [string](../user/sdk/include/klibc/string.h), [formatting](../user/sdk/include/klibc/fmt.h) |

The SDK converts native carried errors where specified; provider CALL may return negative signed status with carry clear. C `int`/pointers/counts and arithmetic representation follow the supported SDCC Z80 target, not a host compiler's defaults.

## Permanent and segmented storage

Code/data requiring continuous visibility is permanent: entry/stack, low syscall staging, event handlers and their closure, CODE adapters/returns and asynchronously used tick state. A CODE segment may hide another segment while called; ordinary pointers into its hidden pages are not valid.

No initialized writable global data is supported in native EXE/SDK linking. Use zero-initialized storage plus runtime initialization; constants and declared DATA/CODE placement obey packer rules. The compact runtime does not supply every ISO C facility; compiler helper/library availability and format widths remain source constraints.

Readers copy descriptors but borrow backing resources. FILE/library singleton state is serialized. Saved mapping descriptors are metadata, not permanently displayed pointers.

## Startup, execution and standalone builds

The nucleus supplies a startup block at `0080h`, entry and permanent stack. Startup initializes BSS/runtime state, splits the counted raw tail and calls `main`. The argument vector contains supplied arguments without a synthetic program-name element. On return, SDK exit attempts buffered output then requests nonreturning teardown; ignored output errors do not change the requested status.

`exec/run` synchronously suspends a parent after the child is fully prepared and source resources close. Child exit restores the parent's exact context. A personality takeover uses a different, one-way lifecycle.

Standalone build rules use the SDK's prebuilt archives/startup; in-tree wrappers build matching inputs. Packing itself does not require the emulator. `make run` additionally stages 8.3 card names and uses MAME plus an OS image/map/plugin; those external prerequisites do not affect ordinary compilation.

### From an argument tail to main

A shell invocation with tail `"FIRST SONG.ZTR" 2` supplies two arguments. The nucleus copies the raw bytes. Startup checks the block version and length, initializes the segment veneer cache where needed and splits a private copy. `argv[0]` is `FIRST SONG.ZTR` and `argv[1]` is `2`. The program name is absent. An empty tail gives argc zero. A returned main status becomes the process exit status.

Spaces and tabs separate unquoted words. Single quotes protect literal text. Double quotes protect separators and support escaped double quotes and backslashes. Adjacent quoted and unquoted pieces form one word. Empty quotes contribute an empty argument. Parsing stops at the buffer end even for an unclosed quote. The SDK admits up to sixteen arguments.

### Choosing an I/O interface

Use a raw FILE handle for a bounded, unbuffered transfer and check its returned byte count. For many small reads, open a buffered stream and let the stream own the handle. For a consumer such as a picture decoder or song player, pass a reader and keep its backing object open. This choice determines who can seek, who must flush, and when the backing storage may be released. Closing a copied reader descriptor cannot close every consumer of a shared cursor.

## Placement and callbacks

### Declaring zones

`ZONES=name=FIRST+COUNT[/code|/data]:...` declares up to four disjoint runs in pages 1–6; ids follow declaration order. Generated `zones.h` names ids/bases/sizes/use and segment ids. [EXE](exe-format.md) owns encoded bytes and entry/stack exclusions.

`OVERLAYS=name@zone:...` declares CODE segments. `DATASEGS=name@zone:...` declares bound data; a data-only CODE-zone segment follows CODE activation rules. `BLOBS=file:...` declares unbound DATA. `PLACE=module=segment` pins members; `PERMANENT=...` retains source closure, and `PRIVATE=...` keeps designated module data/constants with its segment and rejects outside references. `HEADROOM` and `STACK_TOP` affect permanent layout. [The rule](../mk/kos.mk) owns exact accepted syntax; FARn/DATAn/RESIDENT options are refused.

Event/callback closure must stay permanent unless the specific callback metadata proves a shared CODE placement. A handler cannot invoke CODE veneers. View preparation, opening, closing and release are separate. For runtime objects, `xfree` returns `EBUSY` while any view is open; loader segments refuse individual free and release at exit. Keep arithmetic/counts and NUL scans within their public contracts.

## Reporting failures

Failed calls can retain partial buffers/output or local state; see [files](filesystem.md), [graphics](gfx-sdk.md), [KRES](kres-sdk.md), [audio](snd-sdk.md) and [TUI](tui-sdk.md). SDK cleanup often ignores provider/refusal status. Formatting temporary bounds, unbounded string scans, input numeric wrap and narrowed handles/coordinates remain caller constraints on the Z80 target.

Unbound segment image+BSS is at most 65535 bytes under packer admission, with nonempty host payload and row/object/page availability constraints. Bound segments also fit their zones. Runtime success does not follow from satisfying only a format maximum.

## Program and stream budgets

Permanent capacity, declared zones, finite page/object/view/activation pools, private stack and library BSS all constrain a program. The placer leaves configured headroom and emits a plan on refusal. No complete application timing or stack maximum follows from library reservations or default stack options.

Stream planning APIs report configuration/measurements; chosen rates, worst foreground pause and producer slack determine safe buffering. No universal uninterrupted-audio or frame-rate promise applies.

## Implementation locator

[Rules](../mk/kos.mk) · [In-tree SDK wrapper](../user/sdk/exe.mk) · [Placer](../tools/exeplace.py) · [EXE packer](../tools/exepack.py) · [SDK packer](../tools/sdkpack.py) · [Emulator runner](../tools/exerun.py) · [Startup](../user/sdk/src/crt0.asm) · [Veneers](../user/sdk/src/mk2/vcall.asm) · [Native ABI](abi.md)

## Further reading

[Application and build guide](development.md) · [Tutorials](tutorials.md) · [Driver guide](driver-development.md) · [Architecture](architecture.md) · [Memory](memory.md) · [EXE](exe-format.md) · [Files](filesystem.md) · [Graphics](gfx-sdk.md) · [Audio](snd-sdk.md) · [TUI](tui-sdk.md) · [Resources](kres-sdk.md)
