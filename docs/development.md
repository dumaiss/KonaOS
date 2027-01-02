# Application and kernel development

This is a task guide for the KonaOS checkout. Start with the
[progressive tutorials](tutorials.md) if you have not built a program.
[SDK](sdk.md) and [architecture](architecture.md) explain the system;
headers and source definitions own exact contracts and algorithms.

## Application development

### Choose the boundary

Use the SDK for ordinary file, input, drawing, sound and resource tasks. Open
namespace paths and keep typed handles intact; a driver endpoint number is not a
file handle. Put application policy in the application. Use
[driver development](driver-development.md) for a provider or peripheral, and
[kernel development](#kernel-development) for process, mapping or gate work.
There is no returning CP/M/BDOS bridge in the supported application path.

### Set up a program

Build `make sdk KOS_JOBS=1` in the checkout, or unpack a matching KonaOS SDK
release. Copy its `template` directory outside the SDK. Set `KOS_SDK_ROOT` to
the SDK root and use `exe_program` as in [tutorial 1](tutorials.md#1-build-and-run-a-program).
Include `kos.h` before optional SDK headers. The rule supplies ABI include order,
startup and archives; do not add nucleus-private include paths or include `abi/`.
Use source filenames relative to the declaration's directory and `LIBS=gfx`,
`LIBS=snd`, `LIBS=kres`, `LIBS=tui` or `LIBS=tui_widgets:tui` as required.

The standalone archive bundles SDK, TUI and EXE references, not the entire
checkout documentation/source tree. Use these checkout guides alongside the
release; links to source files require the checkout. SDK packaging is defined by
[the packer](../tools/sdkpack.py).

Initialize writable globals at runtime; zero-initialized storage and immutable
constant tables have different placement rules. Keep full mathematical buffer
extents inside target memory and avoid unsupported compiler helpers such as
32-bit multiplication. `main` receives supplied arguments starting at `argv[0]`,
without a program-name argument. Check `argc` before reading it.

### Grow beyond permanent memory

First build without explicit placement. Inspect `build/user/NAME/place/placement.txt`
and the manifest/map when placement refuses or size grows. Reserve stack/headroom
for the actual call path. Then declare [named zones](sdk.md#declaring-zones), CODE
segments for callable overlays and DATA segments for tables/state. Use
[tutorial 3](tutorials.md#3-use-objects-and-named-zones) rather than manually
changing page mappings. Keep callbacks, event handlers and their transitive code,
constants and data permanent. Mark a handler source `PERMANENT=events.c`; placing
only its entry symbol is insufficient. A handler cannot call CODE veneers.

Review pointer tables when adding callbacks to a library: ordinary call
relocations cannot discover every function-pointer edge. The
[program rule](../mk/kos.mk) declares library pointer-member metadata. For private
CODE-local state, use `PRIVATE` with explicit placement and resolve every outside
reference the placer refuses. Do not suppress a placement refusal by hiding
references. Keep pointers only while the matching object/view is valid and shown.

### Files, events and shutdown

Use `/system` for recovery files and `/fs` for card files; select paths explicitly
in examples because production need not contain demo files. Handle short reads,
short writes, zero progress and negative status separately. Buffered acceptance
is not a successful provider flush. Check `fflush` and `fclose`; a failed push can
leave a batch after partial progress, so blind retry can duplicate output.
[Tutorial 2](tutorials.md#2-read-a-file-with-buffered-io) shows a read-only path.

For events, open the device, install a permanent handler with `notify`, arm the
source (for timers, `timer_event`), and keep its handle and closure alive. Consume
counts in foreground work; do not put blocking I/O or overlay calls in the
handler. Before repurposing state, disarm the source and remove its notification,
then close the handle. Check the [event header](../user/sdk/include/kos/event.h)
for the zero-period and null-handler forms. Review each registration and cleanup result before continuing. Process exit is cleanup assistance, not
proof that an ignored release succeeded. A parent invoking `run` is suspended
synchronously and resumes after child exit; children receive fresh standard
handles, not an inherited open-file table. See [process contracts](../user/sdk/include/kos/process.h).

## Build and debug

### Image selection

From the checkout, a production build is `make KOS_JOBS=1`. The nucleus image
lands at `build/konaos.bin`; driver/program/SDK inputs are below
`build/sys`. Keep a custom system's generated configuration separate:

```sh
make KOS_JOBS=1 SYSTEM=production BUILD=build-guide/sys SYSTEM_DIR=build-guide image
make KOS_JOBS=1 sdk BUILD=build-guide/sys
```

`SYSTEM` selects `systems/NAME.json`; it does not create a system definition.
Review its ordered drivers, `boot`, `store` and after-exit policy before building.
`systems/production.json` boots `/system/kview.exe`. The SDK archive is built
from headers, libraries and tools before the KView project in
`UserSoftware/KDesk` extracts it and builds under `build/sys/kview`. The file
browser in `UserSoftware/KFiles` does the same under `build/sys/kfiles`, and `UserSoftware/KSettings` under
`build/sys/ksettings`. The image packer stages them alongside the other ROM programs. This path needs no installed SDK or card.
The [launcher](../kernel/main_policy.c) falls back to shell and then monitor.
See [startup and recovery](boot.md#reset-to-launcher). Required-driver failure
stops startup before the launcher.

| Task | Build target | Result |
|---|---|---|
| Shipping serial shell without host sync | `serial-image` | `build-serial/konaos-serial.bin` |
| Local validation shell with full diagnostics | `validation-image` | `build-validation/konaos.bin` |
| Diagnostic serial console with host sync | `console-serial-image` | `build-console-serial-selftest/konaos-console-serial-selftest.bin` |
| Filesystem scenario | `fs-image` | `build-fs-selftest/konaos-fs-selftest.bin` |
| Channel-call scenario | `ipc-channel-image` | `build-ipc-channel-test/ipc_channel_test.ihx`, the channel-call core linked alone with two test providers |
| Namespace scenario | `ns-image` | `build-ns-selftest/konaos-ns-selftest.bin` |
| XMEM scenario | `xmem-image` | `build-xmem-selftest/konaos-xmem-selftest.bin` |
| SDK demo | `hello-image` | `build-helloworld/konaos-helloworld.bin` |
| Missing/corrupt boot file | `boot-missing-image`, `boot-corrupt-image` | Corresponding `build-boot-*-selftest/` images |

The `console-missing-image` target builds a boot-refusal fixture. Its checked link
and `drivers.man` still include the required SIO driver. Only its
recovery record is omitted, so boot exercises the loader's missing-driver
diagnostic. Ordinary packing requires all linked driver records.

These image targets build; their `*-selftest` counterparts also run focused
software checks where defined. `helloworld-image` includes the SDK check while
`hello-image` is the build-only target. Use the current [Makefile](../Makefile)
for exact prerequisites. Do not infer a target from an older image name.

### Inspect and diagnose

Record the command, compiler version, selected system, input hashes and output
SHA-256 before comparing results. Inspect the generated `sys/system.mk`,
`sys/modules/drivers.man`, nucleus `$(SYSTEM_DIR)/konaos.checked.json` and `$(SYSTEM_DIR)/$(SYSTEM_LINK_NAME).map` (production
`build/konaos.map`) and
program `build/user/NAME/` map, manifest and placement report. Link, pack and map
checks enforce different constraints; a successful link does not prove valid
residency, an admitted image does not prove boot, and boot does not prove a device
operation completed.

If the image fails before normal console output, capture the SIO channel-B early
diagnostic lane at 115200 8N1. Check recovery validation, required image lookup,
dependency resolution, boot and driver init in that order. A missing required driver
is fatal; do not assume a serial fallback. If the shell is running, invoke
`/system/monitor.exe` for diagnosis. Its memory bank selector `0` denotes the
caller's map, and port access is raw I/O after minimum-port admission; consult
[monitor](monitor.md) before writing device ports. Arbitrary kernel-map inspection
is not supplied by a wider help constant.

The SDK's `make run` stages a program on a private card directory and uses
the KonaOS Lua plugin to type its path at a local shell prompt. Run
`make validation-image` in the OS checkout. Then run this command from the
unpacked SDK's `examples` directory.

```sh
make run KOS_RUN=hello KOS_RUN_EXIT=1 \
  KOS_FLASH=/absolute/path/to/KonaOS/build-validation/konaos.bin \
  KOS_MAME=/absolute/path/to/mamepbitz \
  KOS_MAME_PLUGINS=/absolute/path/to/plugins
```

Expect `Hello, KonaOS!` followed by a fresh shell prompt. Keep
`build-validation/konaos.map` beside its image for debugger work. The
production image opens KView at reset. Check the runner's displayed 8.3
card names and see [the rule](../mk/kos.mk) for passing arguments and assets.
An emulator bundle can supply the binary and plugin paths. [Board
results](#board-bring-up) need separate evidence.

### Validation and measurement

Choose a focused build/check for the changed behavior. `make check` invokes
`clean`, rebuilds, checks reproducibility and runs broad discovery. `check-fast`
builds application and test fixtures from this repository before running the
suite. No external game checkout or game build is required. These are OS
validation targets, not SDK application setup steps. To build and run your own
application, use the [VS Code starter](../README.md#start-writing-an-application-with-vs-code)
or the [standalone tutorial](tutorials.md#1-build-and-run-a-program). Do not invoke
the broad validation targets just to validate prose or compile an application. `make clean` removes `build*` artifacts and prior
acceptance images. Copy required artifacts/evidence before authorized cleaning.

When measuring, compare an uninstrumented image with a deliberately instrumented
one and state which path is timed. `phase-image` builds IOC phase instrumentation;
it does not establish zero observer effect. Include syscall staging, buffer
capture, provider work, return copies, SDK buffering and completion waits in a
full-path comparison. Compare counters with wall time and real device completion;
submission/queue acceptance is not completion. Maintain stream refill slack for
the worst foreground pause, not just average throughput. Keep transport chunks,
record boundaries, ring wrap and zero/short reads explicit.

### Shared build machines

For shared heavy jobs use one foreground lock, at least 6 GiB available RAM,
`KOS_JOBS=1`, one OMP/BLAS thread, a timeout and a 4 GB address-space limit.
Serialize builds. Capture stdout/stderr, elapsed time, failure/skip reasons,
image names and hashes. Do not call a missing prerequisite a pass.

These limits keep concurrent heavy jobs from exhausting memory or changing the
same build artifacts. Without isolation or serialization, a failed build can
reflect resource pressure or another job's writes rather than the source being
tested. This is a shared-machine workflow, not a memory requirement of the OS.

### Board bring-up

1. Select a system whose console matches the available display/HID or serial
   setup. Build the image, record its 512 KiB length and SHA-256, and retain its
   matching map and manifest. Check the board configuration, ROM device and programmer
   wiring against the actual machine; an external programmer has its own
   commands.
2. For the first start, program `build/konaos-flash.bin` from `make flash-image`
   with an external programmer and verify readback against the retained hash. It
   contains the [boot loader](loader.md), which installs later images without a
   programmer and without changing itself. The serial and test images start
   without the loader and are programmed as they are. Connect the early SIO-B diagnostic lane at
   115200 8N1 and the configured normal console. Reset and capture the full boot
   transcript. A software restart does not guarantee reset of peripheral state.
3. Confirm required drivers and the selected program. Local production opens
   KView. Hold Escape through reset for the recovery shell. For the full
   exerciser, boot the validation image and run `/system/hwtest.exe` only
   when the attached hardware matches its prerequisites.
4. For automated capture, start `make smoke-hardware SERIAL_PORT=/dev/ttyUSB0`
   after the image exists. The Make target prints the expected image and hash,
   then starts serial capture. Wait for `serial_smoke: listening on ...` before
   pressing RESET on the board; the tool captures the boot transcript while it
   waits. It does not flash ROM. `smoke-hardware-hwtest` uses the validation image and requests SERIAL input
   at its local shell with three ESC bytes and then runs the exerciser.
   `smoke-hardware-shell` and `smoke-hardware-console-serial` both synchronize
   the serial image with AA55. The former checks an echo-paced session through
   shell relaunch. The latter launches the monitor from the shell, runs `r`
   and requires the system row. The filesystem image hands off to the monitor
   after the child and parent verdicts. Read [the smoke implementation](../tools/serial_smoke.py) for wiring,
   host synchronization and each mode's prerequisites.
5. Save card-present and card-absent observations, failed stages, device setup and
   reset method with the image hash. Hardware validation requires these observations. Simulator/MAME results do not establish wiring, interrupt
   timing or analog behavior.

## Kernel development

### Locate the change

Start at [architecture](architecture.md) and [memory](memory.md), then choose
one boundary and follow its callers before editing:

| Task | Starting points and related contracts |
|---|---|
| Reset or launcher | [bootstrap](../boot/start.asm), [main](../kernel/main.c), [boot](boot.md) |
| Syscall or driver crossing | [syscall gate](../kernel/syscall/entry.asm), [dispatcher](../kernel/syscall.c), [channel call](../kernel/ipc/ipc_call.asm), [ABI](abi.md) |
| Process/EXE | [exec](../kernel/process/exec.c), [launch](../kernel/process/launch.asm), [format header](../formats/include/exe.h), [EXE](exe-format.md) |
| Objects, views and stacks | [XMEM syscalls](../kernel/syscall/xmem.c), [views](../kernel/memory/view.c), [view operations](../kernel/memory/view_ops.asm) |
| Namespace/files | [router](../kernel/vfs/router.c), [handles](../kernel/vfs/handles.c), [VFS](vfs.md), [files](filesystem.md) |
| Interrupts/RT | [IRQ entry](../kernel/irq/entry.asm), [RT](../kernel/syscall/rt.c), [memory constraints](memory.md#reachability-during-interruptions) |

### Plan a coherent change

[free-pages.patch](examples/free-pages.patch) is a complete small system call with its
client, its test and its line in the ABI. It is not part of KonaOS: apply it to a copy.

For a syscall change, trace public declaration/record, SDK staging, assembly gate,
dispatch, kernel service and callers; keep error representation and ownership
consistent across them. For a handle limit, inspect tag/generation encoding,
invalid sentinels, narrowing, the channel table and every producer/consumer;
raising one array bound is insufficient. For VFS changes, exercise routing,
provider dispatch, short I/O and close/failed-open cleanup. For EXE changes,
review the format header, host manifest/placer/packer and target loader together,
including malformed input and rollback before parent suspension. The tables in
[EXE](exe-format.md) own wire details. A new device service usually belongs in a
driver, not an added kernel hardware branch.

Before changing residency, locate each instruction, literal, stack and saved
return address across system, working and prepared driver mappings. Preserve mirror-before-OUT,
common gate-stack visibility and caller page-zero identity. Distinguish ordinary
calls from RST entries and NMI; NMI has its own minimal contract and cannot use
ordinary call/mapping/stack-switch machinery. Trace IFF capture/restoration and
EI/return ordering from actual source; do not introduce a blanket DI/EI pair
around a path that must preserve caller state.

### Build, inspect and validate

Use an isolated image directory as above. Compare the linked map and generated
residency inputs in [config/residency.json](../config/residency.json), not
just source size. Fixed, common and prepared CODE and DATA groups have
separate budgets. Count alignment, veneers, stubs, BSS and reserved
stacks within each linked extent.

Reproduce the smallest observable failure first, then validate normal and refusal
paths with the appropriate focused image. Capture mapping identity as well as PC
when stopping in simulator code: the same logical address can name another page.
For a driver change follow [the driver validation procedure](driver-development.md#validate-and-debug).
Measure full-path cost and persistent peripheral state as above. Keep software
acceptance, reproducibility and physical smoke evidence separate. Do not promote
a board result from unchanged bytes alone.

### Declare and check kernel placement

The `kernel` declaration in [config/residency.json](../config/residency.json)
owns object placement. An object row gives its source, primary `place` and
owned `sections`. A section row names the section, its placement class, byte
role (`code`, `data` or `const`) and linker base. An absolute section uses
`null` as its base and keeps its assembler origin. Each class gives a linked
interval and its physical backing. CODE classes also name their permitted
execution banks and can restrict entry to specific contexts. An ordered packed
run derives each area base from the prior compiled extent and its alignment.
Address expressions can name assembler
platform constants with a literal offset.

For C, the primary placement selects its code section. Use the `compile`
field to select declared writable-data and constant sections. Assembly keeps
its explicit sections and declares their homes in the object row. Add a `data` dependency when
the caller must provide movable DATA. Define a gate contract for a crossing
that changes reachability. The exact operand in the compiled object identifies
the transfer. The linker supplies the final address. Entry roots must have
their declared DATA visible in every entry context. IRQ, NMI and RST roots cover
all declared contexts. Copied branch templates identify their execution contexts
and the linked target root that covers them. A transfer through a gate checks
the callee's DATA against the map established by that gate.

#### Review identity-bearing placement records

Offsets use the assembler's object coordinates. The `OBJECT:AREA:OFFSET`
key combines the object stem, linked area name and field offset. Absolute
areas carry their assembler origin in the offset.

| Record | Site and required proof |
|---|---|
| `code_data` | Keyed by directive start. Use `literal` for non-executable data, `call` or `jump` for an encoded opcode, and `operand` for its immediately following relocated word. A transfer also names `target`. A copied template lists its execution `contexts`. An SDCC `jump-table` cell names the dispatcher instruction offset in `dispatch`; the checker binds its selector range, index calculation and linked same-contribution target. The `identity` covers the directive bytes and its relocations. |
| `gates` | A row names `object`, `area`, the exact operand `site` and `target`, plus `entry`, `transfer` and `return` contexts, `stack`, `clobbers` and the `contract`. Add `data`, `provider` or the bank `select` instruction offset where applicable. The `identity` covers the emitting area. |
| `writers` | Keyed by the OUT instruction start. Record `slots`, the `contract` and area `identity`. An immediate-port writer records its `port` and signed `operand` offset relative to OUT. Recognized loops may include `form`, with `boot` or `common` when the contract establishes those protected mappings. |
| `data_sites` | Keyed by the relocated operand. Record the exact `target`, applicable `context`, `contract` and area `identity` for that DATA access. |

A literal run starts immediately after an unconditional transfer. Roots
and direct branches, including relative branches and gate targets, must
land at linked instruction starts. An encoded CALL or JP counts as an
instruction start. Relocations stored in literals must resolve inside an
admitted literal or within the named non-executable contribution. A
one-past-end address of that contribution remains a valid bound.

The reset copy list is a generated literal. Its expected bytes come from
the selected ROM and SRAM page pairs. The checker also binds the reset
instructions before that list and verifies the final linked copy pairs.
The IOC measurement image uses `make phase-image`. The build selects the
instrumented IOC and FAT declarations for their switch cells, callbacks and
port-writing instructions.

Inspect a site from a linked native build. The explicit link target produces
the map and HEX even while a new site awaits review. Run these commands in
Bash from the source root.

```bash
dir=build/residency-native
make KOS_JOBS=1 RESIDENCY_OBJDIR="$dir" "$dir/fixture.ihx"
read -r -a names <<< "$(sed -n 's/^KERNEL_NATIVE_OBJECTS := //p' "$dir/placement.mk")"
objects=()
for name in "${names[@]}"; do objects+=("$dir/$name.rel"); done
python3 tools/kernelplace.py inspect "$dir/placement.json" \
  --map "$dir/fixture.map" --hex "$dir/fixture.ihx" \
  --site view_ops:_CODE:0x1 --identity directive --objects "${objects[@]}"
```

Use `--identity native` for gate, writer and DATA-site records. Inspection
prints the object offsets, original and relocated bytes, exact relocation
targets and observed identity to standard output. Review the bytes and
operands against the intended contract before recording an identity in the
declaration. Mismatch diagnostics include the observed bytes and identity.

Build and independently replay the mapped native profile from the source root.
Use an existing output directory outside the checkout.

```sh
python3 tools/gen_view_layout.py --check
python3 tests/system_residency.py --stage p3-c2 --action build --output "$KOS_NATIVE_OUT"
python3 tests/system_residency.py --stage p3-c2 --action verify --output "$KOS_NATIVE_OUT"
```

The native profile can also be compiled, linked and checked directly with
`make KOS_JOBS=1 residency-native-placement`. It writes the plan, map, Intel
HEX and checked placement receipt under `build/residency-native/`. The receipt
records the linked operands, executable-area data declarations, prepared
manager provider, DAT writer sites and open indirect targets. Link and
read-only checking re-derive the saved plan from the current declaration and
inputs before admitting it. A rejected crossing names the caller, target,
placement classes and required gate. See the [test catalogue](../tests/README.md)
for the exercised boundaries.

Run the nucleus boot stage listed in the test catalogue with separate build and verify actions to exercise boot
preparation, fixed and copy stack boundaries, the native manager, and service
success and refusal. The stage scans the actual compiled nucleus graph and
replays reset through pre-service readiness. The `residency-nucleus-boot`
Make target checks that the emitted startup packet matches the linked
providers. The stage receipt pins sources, tools, link outputs and mapped
results for read-only verification.

The normal image target passes the placement receipt to the ROM packer. The
receipt identifies the linked input bytes and the physical ROM pages used by
each contribution. The nucleus stage applies the same graph, root, operand and writer checks to its production link. It requires exact pending driver sites and records the linked indirect inventory. The ordinary image checks require complete bindings before ROM packing.
[Application EXE placement](exe-format.md) retains its own build interface.

## Related paths

[SDK](sdk.md) · [Tutorials](tutorials.md) · [Driver guide](driver-development.md) ·
[Graphics](gfx-sdk.md) · [Audio](snd-sdk.md) · [TUI](tui-sdk.md) · [KRES](kres-sdk.md)
