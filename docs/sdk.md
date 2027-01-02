# SDK contracts and program structure

For the prebuilt container and three-file VS Code starter, see the
[SDK image and starter guide](../packaging/README.md).

## Building programs

A program starts with a C entry point, a list of source files and a stack reservation. The SDK supplies startup, libraries, placement tools and the EXE packer. Start with a permanent program, then declare zones if code or assets need more backing than fits in the working map. The [development guide](development.md#application-development) and [tutorials](tutorials.md) walk through building and running an example.

### The programming model

A KonaOS application is an independently built executable, not a collection of functions statically linked into the operating system. It has a process identity, a working memory image, a permanent stack and resources that belong to that process. It invokes services through the ABI, normally using SDK wrappers, and releases its resources when it exits. The shell can launch it synchronously and resume when it terminates.

The SDK supplies much of the system’s application-facing functionality and makes the model practical in C. A simple program should not need to know physical page numbers, the driver's CODE and DATA placement or how to preserve the map when entering a syscall. It can work with a file handle, request a timer reading or call a graphics operation. The libraries supply the appropriate crossing or direct device path. When an application grows beyond permanent memory, the same SDK adds explicit placement, segments and mapped data without requiring the application to manage the LS612 entries directly.

There are two useful levels of knowledge for an application developer. The first is the public contract: what a function accepts, what its return value means and which object it owns or borrows. The second is residency: which code, stack and data must remain reachable while a zone changes or a callback runs. The latter is rarely important for a small entirely permanent program, but becomes central when using CODE segments, DATA views or timer-delivered audio. See [memory](memory.md) for the complete explanation of those mechanisms.

## The SDK as the application's half of the system

The nucleus owns routing, mapping, process lifetime and crossings into services. Drawing, song playback, text layout, file buffering and named-resource lookup belong to libraries running in the application's process. These libraries provide much of what a program experiences as the system's functionality; they are more than convenient spellings of syscalls.

For example, the VIDEO driver negotiates ownership, reports direct-access capabilities and restores a blank hardware baseline on destructive release. During an exclusive graphics session, libgfx handles drawing, mode setup, VRAM layout, glyph preparation and presentation through its backend. The foreground terminal in libcon uses that same graphics backend.

This follows the [architecture's division of responsibilities](architecture.md#12-design-principles): the nucleus and providers supply shared mechanisms and ownership, while SDK/application code supplies application behavior. It also keeps that behavior outside the limited [system execution windows](memory.md#the-system-context-is-a-working-environment-not-a-permanent-flat-kernel). When adding a feature, put hardware ownership, transport and shared device-state rules in the provider; consider a library for rendering, decoding, layout or application-specific policy. Static linking lets each program pay only for the functionality it uses: a utility that never draws need not carry the graphics renderer, and a program that never plays tracker music need not carry the tracker decoder. These features consume application memory when selected rather than permanent driver space in every system.

## Services available to an application

### What the nucleus and providers supply

Applications use typed handles and ordinary files, with optional exclusive graphics/audio/serial paths. Programs can stay permanent or use named CODE/DATA segments and logical zones. The nucleus mediates mapping, process resources and provider calls; providers implement their file and device protocols. Binding a file or device creates a process-local binding to a provider object.

### What the SDK supplies

#### Feature libraries

These libraries are selected according to the application’s needs and turn system mechanisms into application functionality. [libgfx](gfx-sdk.md) draws through the negotiated VIDEO direct-access path. [libui](ui-sdk.md) supplies clipped drawing, graphical input, menus, default-button tracking, proportional scrollbars and two-window geometry. [libsnd](snd-sdk.md) interprets songs and manual voices through SOUND and, for sample playback, the RT path. [libtui](tui-sdk.md) maintains a logical text surface and flushes it through libcon. [libkres](kres-sdk.md) manages named resources in a backing container and supplies readers over them. Each library's chapter describes its lifecycle, ownership and residency requirements.

The graphics and sound libraries can perform direct device operations during exclusive ownership without a syscall for every pixel or register update. Library policy and buffers remain in the application's process.

#### Runtime foundations

The standard program rule links libkos, including compact C support, and includes SDK startup by default. Archive members are selected by use; linking libkos does not pull in every facility. Together, these foundations provide argument parsing, syscall and protocol wrappers, memory/string operations, formatting, buffered I/O and readers.

`NO_CRT0=1` lets a program replace SDK startup with its own entry code, selected by `ENTRY`. This is useful when the program needs a custom runtime or a low-level entry routine instead of the usual C `main` startup. It changes the linked entry code, not the loader contract: execution still begins at `0100h + entry_offset`, with the loader-prepared map and permanent stack, declared BSS already zeroed, and HL pointing to the startup block at `0080h`.

Custom entry code must perform any runtime or segment-support initialization its selected libraries require, copy and parse arguments if needed, and terminate through EXIT. Returning directly reaches the loader's return trap and reports `EFAULT`. See [process entry](abi.md#entry-into-a-process) and the [EXE entry definition](exe-format.md#header-and-segment-records).

For a portable application, the meaningful dependency is on the public protocol or library contract. Direct I/O and mode-specific assets have additional dependencies on the negotiated backend. A program should check capabilities and choose an appropriate path rather than assume that a particular set of ports always denotes a particular device.

## Libraries and placement tools

### Build-time components

| Component | Build responsibility |
|---|---|
| [Program rule](../mk/kos.mk) | `exe_program`, compiler/link roots, library selection and placement options |
| [Placer](../tools/exeplace.py) | Classifies permanent and segmented closure; generates CODE veneers and layout metadata |
| [EXE packer](../tools/exepack.py) | Validates linked layout and emits the executable |
| [SDK packer](../tools/sdkpack.py) | Packages standalone headers, archives, startup, tools and rules |

### Runtime components

| Component | What it provides at runtime |
|---|---|
| [Startup](../user/sdk/src/crt0.asm) | Receives loader-prepared state, copies/splits the argument tail, initializes segment support and calls main/exit |
| [CODE veneers](../user/sdk/src/vcall.asm) | Cross into mapped CODE segments and restore the preceding mapping on return |
| libkos | syscall/protocol wrappers, process and object APIs, readers and stream support |
| [klibc](../user/sdk/include/klibc/stdio.h) | Compact C support, memory/string operations, formatting and buffered stdio; supplied with libkos |
| [libcon](../user/sdk/include/kos/console.h) | Foreground terminal state, session transactions and presentation through libgfx |
| [libui](ui-sdk.md) | Drawing and interaction for a 512×212 graphics session, linked with `LIBS=ui:gfx` |
| [libgfx](gfx-sdk.md) | Graphics sessions, drawing, fonts, uploads and presentation through a negotiated backend |
| [libsnd](snd-sdk.md) | Song decoding, voice/playback state, buffering and timed sound output |
| [libtui / widgets](tui-sdk.md) | Logical text surfaces, layout, controls and console updates |
| [libapp](app-sdk.md) | Sealed APP authoring, launch resolution and origin-based resource access |
| [libkres](kres-sdk.md) | Named-resource lookup and mutation, adapters, caches, readers and staged loads |

These libraries are the implementations of the application services described above. Static linking selects the members a program uses; the list is not a requirement to load every library into every process.

The placement pipeline links program/library members, derives areas/relocations, classifies permanent/segment closure and emits CODE veneers plus manifests before packing. Explicit pointer-member metadata covers callback tables that ordinary call relocations cannot discover. Module placement is therefore a runtime visibility contract, not just size optimization.

### Build-time placement is part of the application architecture

The build tools have a job beyond compiling C and producing a flat binary. They know the logical addresses at which the program's permanent and segmented code will run. They can derive call and data relationships from object files, select library members, construct the needed CODE veneers and check that each segment fits the zone for which it was linked. The resulting EXE describes the image and its storage requirements to the loader.

```text
 C / assembly + library members
                |
            compile/link
                |
    classify permanent closure and segments
                |
       generate CODE veneers and layout
                |
        validate and pack EXE
                |
      loader creates process and segment objects
```

This is what makes ordinary C call syntax usable for many calls across CODE segments: the placement pipeline inserts the permanent crossing machinery before producing the final executable. It cannot infer every possible function-pointer relationship from ordinary direct call relocations, which is why callbacks and pointer-member metadata have explicit placement rules. A map report is valuable not merely for fitting code, but for understanding which instructions will be reachable when those calls execute.

The SDK's static archives also allow an application to select the functionality it needs. A command-line utility should not carry graphics rendering or the tracker decoder simply because those libraries exist. Selecting additional capabilities increases the linked code and data closure, and some of that closure must remain permanent when a callback uses it.

### Build a program against an installed SDK

For a source file `hello.c` in the project directory, set `KOS_SDK_ROOT` to the extracted kit and include its application rule in the Makefile.

```make
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,hello,.,hello.c,STACK=256))
```

Run `make hello`. Inspect `build/user/hello.exe` with the kit's `tools/exepack.py dump` command. The map and placement report show which members linked and which must remain permanent. The standalone kit includes the [text UI manual](tui-sdk.md) under its package filename alongside the SDK and EXE references.

### What a small application needs

A permanent application can begin with an ordinary entry routine. The SDK startup supplies the C runtime boundary, interprets the argument tail and exits through the process interface when the routine returns.

```c
int main(void)
{
    /* Perform application work through SDK libraries. */
    return 0;
}
```

The useful next step is to include the appropriate SDK header for the work the program actually does. The tutorials provide concrete working examples of console I/O, file operations and packaging; there is no need to begin with a manually marshaled RST call. Use the EXE packer's dump and the linked map to distinguish the code that became part of the program from the facilities offered by the complete SDK.

When the program runs under MAME, it is still the same EXE consuming the system's public interfaces. Emulator staging and the OS image are development prerequisites, not parts of the application's source or its runtime ABI.

## Public interfaces

Include [kos.h](../user/sdk/include/kos.h) and appropriate public SDK headers. The build puts the ABI include root before wrapper headers so quoted `kos/...` references resolve correctly; clients do not include nucleus-private `abi/` paths.

| API family | Public contract |
|---|---|
| Console, keys, keyboard, mouse, joy | [console](../user/sdk/include/kos/console.h), [key](../user/sdk/include/kos/key.h), [keyboard](../user/sdk/include/kos/keyboard.h), [mouse](../user/sdk/include/kos/mouse.h), [joy](../user/sdk/include/kos/joy.h) |
| Files/objects/processes | [fs](../user/sdk/include/kos/fs.h), [ipc](../user/sdk/include/kos/ipc.h), [process](../user/sdk/include/kos/process.h) |
| Objects/views/segments | [xmem](../user/sdk/include/kos/xmem.h), [seg](../user/sdk/include/kos/seg.h) |
| Events/timers/RT/serial | [event](../user/sdk/include/kos/event.h), [timer](../user/sdk/include/kos/timer.h), [rt](../user/sdk/include/kos/rt.h), [serial](../user/sdk/include/kos/serial.h) |
| Readers/stream planning | [reader](../user/sdk/include/kos/reader.h), [stream](../user/sdk/include/kos/stream.h) |
| Drawing/audio/resources/TUI | [gfx](../user/sdk/include/kos/gfx.h), [snd](../user/sdk/include/kos/snd.h), [kres](../user/sdk/include/kos/kres.h), [tui](../user/sdk/include/tui.h) |
| Compact C support | [stdio](../user/sdk/include/klibc/stdio.h), [string](../user/sdk/include/klibc/string.h), [formatting](../user/sdk/include/klibc/fmt.h) |

The SDK converts carried errors where specified. Provider messages on bound handles go through one entry, `kos_call(handle, &msg)` in [ipc](../user/sdk/include/kos/ipc.h): it loads the `RST 20h` registers from a `struct kos_msg` (op, DE, HL, buffer, buffer word), returns the provider's signed result in HL and stores the DE and BC reply words in the message. A structural refusal returns `-errno` and sets the message's `refused` flag, so a wrapper can tell a stale handle or inadmissible buffer from a provider that ran and failed. The typed wrappers (file, console, timer, sound, joystick, keyboard, mouse, serial, graphics) are thin functions over it and keep their documented C results. C `int`/pointers/counts and arithmetic representation follow the supported SDCC Z80 target, not a host compiler's defaults.

### Foreground presentation

The standard link searches libcon and libgfx automatically. A program that only reads logical keys can omit the renderer. An interactive child calls `console_start()` before its first input. Ordinary local display writes and invited output-only programs attach on first delivery. A silent or exclusively graphical child can skip attachment. Never start a terminal from a callback.

Input and output have independent routes. Local input uses HID and a bounded serial rescue scan. Three consecutive ESC bytes switch the selected input and enable a sticky serial copy of local output. Polling retains the selected byte until read. A kernel-launched root discards up to 160 incoming bytes per selected source on reset. A serial-only root uses no VIDEO or HID operations. Files keep their own read and write semantics. A missing route does not authorize a substitute. Check `console_info` before submitting semantic records, especially after a switch to mirrored output.

A publisher owns one 8192-byte XMEM allocation named `KOS.TERM`. Participating processes use bounded transfers and their own acquisitions. The record contains terminal, cursor and decoder state, a generation, identities and sequence numbers. A matching committed request is consumed before drawing. Ordinary launches cannot import it. A matching reply transfers staged keys, replay and partial sequences exactly once. A failed launch retains the original input. Only an untouched request permits retention of private decoder state after a nonparticipant runs. On uncertain custody, discard the suspended input and retire the transaction chain. Preserve history separately in the application.

```c
int status, result;
if (console_start() < 0) return 1;
result = console_run("/fs/BIN/hello.exe", "", &status);
if (result < 0) return 2;
if (result == CONSOLE_LOST) return status;
if (result == CONSOLE_RESTART &&
    (console_close() < 0 || console_start() < 0)) return status;
return status;
```

Every nonnegative result means the child ran, even when its 16-bit status is FFFEh. Never retry that launch. A healthy return preserves arbitrary pixels. A destructive graphics return gives a fresh display. A lost committed reply can require a publisher restart, including after a destructive grandchild. A nested participant cannot republish its parent's name. It finishes without a valid reply if its continuity is uncertain. The publisher must retire before sequence exhaustion. Ordinary display close releases the drawing row before the guard. An uncertain IRQ cleanup requires reboot.

The permanent output front keeps a 128-byte pending batch and an independent 128-byte transfer stage. It validates the complete semantic stream in the caller's map and borrows visible spans directly. Raw spans stop at either edge of the terminal CODE zone. A single straddling semantic record or packed bitmap row is copied whole. Each synchronous call restores the caller map before reading another header. For a private three-page CODE placement as in [KonaEdit](../UserSoftware/KonaEdit/Makefile), define `const uint16_t console_window[2] = {0x6000, 0xc000}` permanently, using the actual zone bounds. Keep the front, its helpers, exit target, decoder and all callback closures permanently visible. The terminal, its graphics state and fonts may occupy private storage together. Verify the final placement report.

### Migrating to EXE ABI 6

Rebuild applications, test fixtures and card copies using the matching SDK. The executable format remains KEX2 format 4. An ABI 5 binary fails before launch with KOS_EABI (1Ah). The shell reports “incompatible EXE ABI”. Selector 05h takes the 13-byte START record. Extent launch uses an option on START, and 14h is no longer a launch operation. The SDK still provides synchronous EXEC through START followed by WAIT. Device class and type 6 are reserved. Replace direct console binding and operation messages with the public SDK above. Standard input and output are independent inherited channels. A keyboard-only program can read logical keys without activating the renderer. Serial and redirected output need no display lease. The recovery monitor alone opts into secondary serial command bytes with `console_aux_read`.

Each process has 32 XMEM object slots including loaded segments, 16 prepared views, 16 CODE activations and 16 channels including its standard channels. A numeric handle resolves only in the calling process. Equal values in different programs can denote different resources. Never pass a handle as a shared identity. Use a publication name for a shared page or START for standard-channel transfer. A child receives its own channel numbers. Discard local handles after successful final release because generations wrap. A failed `xfree` preserves ownership. If it reports `EBUSY`, close the open views and retry.

There are 16 publication slots across the machine. Publishing uses no additional XMEM object. The first open of a publication uses one local object. Further opens in that process return the same handle, up to 255 outstanding acquisitions. Release each acquisition separately. Withdrawal prevents discovery while existing holders keep access until their last release or exit. XMEM capacity failures report `KOS_ENOSPC`, exhausted local channels report `KOS_EMFILE`, and provider limits apply independently.

Use `console_run` for foreground text children. An ordinary `run` does not invite another renderer. One root publication occupies one XMEM page, one name and the source object. Each cooperating child opens the name to obtain its own local acquisition handle. A private graphics client opens the display before starting text presentation. After its own successful destructive close it can show final diagnostics on a fresh local screen until exit. The parent starts a fresh display when it returns, so that local report is transient. A configured serial copy remains on the serial lane. Epoch loss or a quarantined provider cannot authorize stale display import.

### Synchronous launch without a terminal invitation

Use [kos_exec_status](../user/sdk/include/kos/process.h) when a foreground caller needs to distinguish a refusal from every possible child status. Finish output and give up drawing and input custody first. The call does no flush and sends no invitation. A terminal participant that wants to transfer presentation state should use `console_run`.

```c
uint16_t status;
int error = kos_exec_status("/fs/BIN/hello.exe", "", &status);
```

Zero in `error` means the child ran. All 16 bits of `status` then belong to the child, even FFFBh. On refusal the call returns a negative error and leaves the output unchanged. Resume your own display and input on either path. Never retry merely because a completed status resembles an error.

Keep the NUL-terminated path (1–127 bytes), optional raw tail (up to 123 bytes) and required writable status word in private mapped memory for the duration of the call. A null tail means empty. A null path or output, an empty path or excessive length returns `-KOS_EINVAL`. Use only in serialized foreground code. The signed results of `run` and `kos_exec_launch` retain their existing ambiguity.

Pass `KOS_EXEC_PAUSE` to `kos_exec_options` with the same path, tail and status arguments to request a local console pause. Flags of zero give ordinary `kos_exec_status` behavior. The request applies to one launch. The SDK uses a twelve-byte version-zero record beginning with hex `00 4B 50`, followed by nine zero bytes. The terminal consumes the record once. The low-level invitation launcher treats version zero as an empty offer, so a received pause cannot be passed onward as an invitation. A child can make its own explicit request for a separate launch.

A child linked with the SDK's pause-aware console can retain delivered local text through its first explicit `console_close` or exit. It flushes pending bytes, checks drawing and keyboard admission, drains queued input up to a bounded limit and waits for Space followed by a period. The child's own input remains available while it runs. File and serial output, unavailable routes, failed final delivery and children that never start a local renderer skip the wait. A disconnected keyboard or failed link that still reports ready can leave the wait active.

### Cooperative launch

Use [channel_control](../user/sdk/include/kos/ipc.h) with `KOS_CHANNEL_TYPE` on each nonzero standard channel separately before choosing input or output. Route selection never opens a device. A guard has no public protocol. A checked VIDEO yield consumes the drawing channel on either zero or `KOS_YIELD_LOST`. On negative refusal the live holder must still close or yield.

The low-level [process calls](../user/sdk/include/kos/process.h) support a serialized cooperative launch. Retain private expectations, finish output and release drawing rights before `kos_exec_launch`. An ordinary `run` sends no invitation. A cooperating recipient calls `kos_exec_take` once and checks the version, publisher identity, session, transaction, generation and actual channel types before accepting published state. A nested caller keeps its incoming transaction for its own reply and offers a distinct transaction to the next child. No grant, pointer, alias or device handle travels in the invitation. The process must acquire its own resources. A launch refusal leaves the caller responsible for its suspended state.

### Reading the public interface families

An application usually begins with process and console facilities, then chooses a file or device interface. Raw namespace calls and `kos_call` are useful for typed protocols and lower-level services; the file wrapper translates the conventional file operations; compact C support handles ordinary memory, string, formatting and buffered-stream work. Higher-level libraries then build on those facilities rather than requiring new kernel operations for every use case.

The relevant header is the precise reference for the function's parameters, returned counts and supported flags. This chapter describes how to choose the interface, while [filesystem](filesystem.md) explains I/O semantics and the focused [graphics](gfx-sdk.md), [audio](snd-sdk.md), [text UI](tui-sdk.md) and [KRES](kres-sdk.md) manuals explain their application-specific lifecycle.

Timing facilities also have different purposes. Polling the monotonic timer lets foreground code measure elapsed time; a subscribed event lets a permanent handler advance bounded work when the system delivers notifications; RT registration and the IOC clock provide the much narrower NMI execution path used by sample playback. A callback is not a concurrent process, and an RT handler is not an unrestricted C interrupt routine. Pick the mechanism that matches the deadline and residency requirements.

### Choosing an input source

Use `kos/key.h` for logical keys on inherited standard input. A serial user
can therefore control the program. `key_pending()` can read several bytes
and stage one complete key. Call `key_poll()` to consume it. A lone ESC
completes immediately if no second byte is available. A recognized CSI or
SS3 prefix can wait for more input across polls.

Use `kos/keyboard.h` to read the physical keyboard explicitly, even when
standard input is serial. These are translated bytes, including control
characters and pieces of escape sequences. They are not USB scan codes.
Use one consumer per queue. Polling both APIs for the same logical input
can take a byte that the other decoder needs.

```c
#include "kos.h"
#include "kos/keyboard.h"

int read_keyboard_once(uint8_t *bytes, unsigned int capacity)
{
    int handle = keyboard_open();
    int count;
    if (handle < 0)
        return handle;
    count = keyboard_read(handle, bytes, capacity);
    (void)keyboard_close(handle);
    return count;
}
```

Process exactly the returned byte count. For one byte, `keyboard_getc()`
returns NUL as 0 and reports empty input as `-KOS_EAGAIN`. `keyboard_type()`
puts bytes behind the keys that wait, for whoever reads next. A poll leaves
fetched bytes in the driver queue. An unavailable link can look empty.
The OS handles transport and backoff. Never repeat a consuming request
on the assumption that a failed transfer left the original data intact.

Use `kos/mouse.h` for independent input. Open with `mouse_open()`, then
choose `mouse_read()` for the original nine-byte report, `mouse_read_edges()`
for the same report plus released buttons in its return value, or
`mouse_track()` for a tracker initialized with `mouse_init()`. Each reads
once. Negative results indicate errors. A press and release may both be
present for the same button. The sets record neither order nor count.
Older firmware returns zero for the release set. Clear accumulated
`pressed`, `released` and wheel motion after handling them. Release the channel with
`unbind()`. Mouse and explicit keyboard reads need no console setup,
graphics lease or visible pointer. Pointer drawing links separately.

## Permanent and segmented storage

Code/data requiring continuous visibility is permanent: entry/stack, the SDK's 45-byte low data at `0100h` (syscall scratch and namespace blocks; the program's code starts at `012Dh`), event handlers and their closure, CODE adapters/returns and asynchronously used tick state. A CODE segment may hide another segment while called; ordinary pointers into its hidden pages are not valid.

EXE/SDK linking does not support initialized writable globals: [startup](../user/sdk/src/crt0.asm) has no copy step from SDCC’s `_INITIALIZER` to `_INITIALIZED`, and the [EXE packer](../tools/exepack.py) rejects either area when nonempty. The loader zeros declared BSS; constants are carried in image bytes under the placement rules. Use zero-initialized writable storage and assign its initial values at runtime. SDCC 4.5 has a fault that can break a call: with several long arguments that use global variables, the last one may be lost. Calculate such values into local variables first, as in `type()` of the [editor example](../user/sdk/examples/editor.c). The compact runtime does not supply every ISO C facility; compiler helper/library availability and format widths remain source constraints.

Readers copy descriptors but borrow backing resources. FILE/library singleton state is serialized. Saved mapping descriptors are metadata, not permanently displayed pointers.

### Permanent storage and logical zones

A process starts with memory for each of its seven primary pages that no zone covers, and common. Within the ordinary application space the EXE can reserve disjoint CODE and DATA zones. A zone's addresses remain part of the logical layout, but the pages displayed there can change. A closed zone has no memory: do not store anything there and do not pass a buffer there to a call. Permanent code and data must occupy addresses outside those zones.

Imagine a program with a permanent main loop, one CODE zone for several decoders and one DATA zone for a streaming image buffer. The code zone can display a decoder when a veneer calls it, then another decoder when needed, without requiring both to be present in the permanent image. The data zone can display successive portions of an XMEM image object. The permanent stack, current session handles and callback state remain accessible throughout.

```text
  process home image
  +---------------------------------------+
  | permanent | CODE zone | DATA zone     |
  +---------------------------------------+
                   |            |
       select decoder A/B       expose a portion of object
                   |            |
       return restores prior    close restores prior backing
```

The resulting address space is not a flat heap of all process-owned pages. Ownership of an object and its current visibility are separate. Use a handle plus offset to retain a long-lived reference; use a temporary mapped pointer only while its view is active. A pointer returned from a DATA zone cannot be stored and reused after the view closes merely because the object is still allocated.

An ordinary call to a CODE segment uses a generated permanent veneer and an activation. It differs from calling a permanent function because the caller's instructions may disappear while the callee executes. Return must restore the predecessor's mapping before resuming those instructions. This is the reason for the restrictions on function pointers, permanent closure and stack placement, not a convention the programmer can ignore when ordinary tests appear to work.

## Startup, execution and standalone builds

On exit, the SDK saves the status on the application stack while it attempts
buffered console output, open stream flushes and session retirement in that order. It ignores flush
errors. Flush explicitly when the program needs to check delivery. The
permanent exit code holds three optional callback slots. An input-only
program can return from `main` without linking the console output buffer.

The nucleus supplies a startup block at `0080h`, entry and permanent stack. The loader zeros declared BSS; startup initializes SDK runtime state, splits the counted raw tail and calls `main`. The argument vector contains supplied arguments without a synthetic program-name element. On return, SDK exit attempts buffered output then requests nonreturning teardown; ignored output errors do not change the requested status.

An integer division or remainder by zero ends the program the same way, with status 129. This holds for all 16- and 32-bit
types and also in event handlers. Programs in KonaM2 behave alike, so C and Modula-2 modules can be mixed. A real-time (NMI) handler cannot
exit and must check its divisors itself. Division by a zero constant is reported by the compiler.

`run` and the typed execution functions suspend a parent after the child is fully prepared and the source closes. Child exit restores the parent's exact context. A personality takeover uses a different, one-way lifecycle.

Use `kos_exec_extent` when you already have the byte coordinates of a complete native image inside a file. Set the optional invitation or pause explicitly and finish any output before calling. The function returns zero after a completed launch and stores all 16 exit status bits separately. A negative return reports refusal with the status word unchanged. A launched program can call `kos_exec_origin` with a `char path[KOS_PATH_MAX]` buffer and reopen the source by the returned absolute path even after changing directories. Check both the query and the subsequent open. The [process declarations](../user/sdk/include/kos/process.h) give buffer and carrier rules. [VFS](vfs.md#current-directories-and-synchronous-children) describes the origin's lifetime.

Standalone build rules use the SDK's prebuilt archives/startup; in-tree wrappers build matching inputs. Packing itself does not require the emulator. `make run` stages 8.3 card names and uses the MAME plugin to type at a shell prompt. For unattended runs, set `KOS_FLASH` to the shell-first validation image. The local production image opens KView.

### From an argument tail to main

A shell invocation with tail `"FIRST SONG.ZTR" 2` supplies two arguments. The nucleus copies the raw tail supplied by the launching process into the child’s startup block at `0080h` (see [Entry into a process](abi.md#entry-into-a-process)). Startup checks the block version and length, initializes the segment veneer cache where needed and splits a private copy. `argv[0]` is `FIRST SONG.ZTR` and `argv[1]` is `2`. The program name is absent. An empty tail gives argc zero. A returned main status becomes the process exit status.

Spaces and tabs separate unquoted words. Single quotes protect literal text. Double quotes protect separators and support escaped double quotes and backslashes. Adjacent quoted and unquoted pieces form one word. Empty quotes contribute an empty argument. Parsing stops at the buffer end even for an unclosed quote. The SDK admits up to sixteen arguments.

### Root shell results

An ordinary child may return any 16-bit status. Only a shell whose GETINFO flags include `KOS_PROCESS_FLAG_KERNEL_PARENT` uses the root conventions from `<kos/process.h>`. `KOS_ROOT_DESKTOP` (4B56h) requests a new desktop after the local recovery shell exits. `KOS_ROOT_SHELL_FAILED` (4B45h) reports a failed root shell startup. The root shell maps both values to `KOS_EIO` on ordinary exits, including a child status forwarded after loss of the console. A nested shell preserves all 16 bits. The launcher interprets the desktop request only while running the recovery shell under the desktop policy.

### Choosing an I/O interface

Use a raw FILE handle for a bounded, unbuffered transfer and check its returned byte count. For many small reads, open a buffered stream and let the stream own the handle. For a consumer such as a picture decoder or song player, pass a reader and keep its backing object open. This choice determines who can seek, who must flush, and when the backing storage may be released. Closing a copied reader descriptor cannot close every consumer of a shared cursor.

### Resource ownership across process execution

Use [kos_start, kos_wait and kos_process_event](../user/sdk/include/kos/process.h) for asynchronous work. Save the entire five-byte identity. START returns after reservation. `kos_start_extent` does the same for an image inside a file, such as the range `app_resolve` reports for an APP. Keep the executable or containing APP unchanged throughout starting. Poll reports `-KOS_EAGAIN` while running or `-KOS_EHELD` if a blocking wait is required. A successful collection writes an unsigned status exactly once. A later loading failure consumes the result with `-KOS_ELOAD` and leaves status untouched. Do not poll that identity again. `kos_kill` ends a started program and everything below it. Collect it afterwards as usual, with status `KOS_STATUS_KILLED`. Data still in its stdio buffers is lost, so an output file may be incomplete. Both synchronous EXEC and extent helpers propagate this error. A loading or parked child can hold one of the eight IOC-FAT open files. A plain background start has no standard handles. The SDK's ordinary EXEC and extent helpers use START with foreground custody followed by a blocking WAIT. The kernel returns the lender's tags when the child retires. Use exclusive launch for sustained polled serial input. See [process operations](abi.md#process-operations) and [scheduling](architecture.md#scheduling-and-ownership).

### Wake another program

Put the message in [shared memory](../user/sdk/include/kos/xmem.h) and use `kos_notify` to tell the other program to look. Get your own identity with `kos_self` and publish it in the shared page. The receiver sleeps in `kos_wait_any`, which can also select input and ended children. Bits do not count: drain the whole queue before sleeping again. Publish the queue position last, then notify.

A server that keeps something for its clients selects `KOS_EV_DEATH` too and then asks `kos_alive` about each registered client. This also covers a client that was killed, and it need not be a child. Register a client first and check `kos_alive` afterwards, so that an end in between is not missed. For a limit, pass 1 to `KOS_TICKS_MAX` ticks of 6.4 ms and expect `KOS_EV_TIMEOUT`.

### Windows on the desktop

[desktop.h](../user/sdk/include/kos/desktop.h) connects a program to KView. The program chooses window numbers and keeps its own record of what it shows. KView draws, moves and stacks the windows and repaints them without asking. The [KView SDK](kview-sdk.md) shows every widget, menu and dialog with a picture and an example.

Declare one page as a DATA zone, for example `ZONES=page=4+1/data`. The library maps the shared page there only during its own calls.

```c
#include "kos/desktop.h"
#include "zones.h"

int main(void)
{
	struct kv_packet e;
	int rc = kv_connect(ZONE_PAGE);

	if (rc == -KOS_EHELD) return KV_RESTART; /* KView starts it again */
	if (rc) return 1;
	if (kv_create(1, 60, 40, 200, 80) || kv_title(1, "Notes") || kv_show(1)) return 2;
	while ((rc = kv_wait(0, KOS_FOREVER)) > 0)
		while (kv_event(&e) > 0)
			if (e.op == KV_CLOSE_REQUEST) return kv_close(1);
	return rc == -KOS_ESTALE ? 0 : 3; /* the desktop has gone: save and end */
}
```

- **EHELD** means that the desktop has given its display away, usually to this very program. End with `KV_RESTART` and KView starts it again beside itself with the same arguments. A program started in a shell inside KView gets the same answer.
- **Positive results** of the window calls are refusals by KView, such as `KV_NO_ROOM`. Negative ones are errors of the connection.
- **ESTALE** is reported once when the desktop has ended. Save without asking and end. The next desktop or shell starts only after all programs have ended. After five seconds KonaOS ends those that remain, and it refuses new programs until then.
- Use `kv_wait` instead of `kos_wait_any` while connected. It accepts your own reasons and limits as well.
- The [notes example](../user/sdk/examples/notes.c) opens two windows and declines the first close request.
- `kv_widgets` fills a window with widgets: panels, labels, buttons, text fields, lists, tabs, toggles, cycles, scrollbars, matrices, text grids and pictures. The program hands over one block of records and texts, KView keeps a copy, draws it and handles the mouse and keyboard. `kv_update` and `kv_text` change single widgets. For a list KView asks for the visible rows with `KV_NEED_ROWS`, and `kv_rows` delivers them. The [gallery example](../user/sdk/examples/gallery.c) shows all of them.
- **A tab strip is only the row of titles.** Put each page into a panel, show one and hide the others when `KV_CHANGED` comes. A radio group works by itself: toggles with the same number from 1 to 127.
- **A text editor uses `KV_GRID`.** KView draws characters with colours and the cursor, scrolls, and passes every key and mouse place to the program. The text stays in the program, `kv_rows` sends the lines that have changed, `kv_cursor` moves the cursor. `kv_line` does both for the line with the cursor, and then the desktop shows the next letters itself: about 65 ms from the key to the finished picture, however long the program takes. With `KV_MOVE` the lines below an inserted one move as a picture. Several keys can arrive in one `KV_KEY`: change the text for all of them, then send the lines once. Send only lines that can be visible, because KView keeps no others. See the [editor example](../user/sdk/examples/editor.c).
- **A picture is a list of pixel rows** and is asked for in the same way. It must fit into the 6.5 KB that a window has for all its rows: 160 × 100 with four colours needs 4.1 KB. For scrolling put a `KV_SCROLLBAR` beside it and answer its `KV_CHANGED` with `kv_update` and `KV_POS`.
- **Slow work needs a sign.** `kv_busy` turns the pointer into an hourglass for about two seconds of work. For longer work write into the window what happens, or use `kv_progress_open`.
- `kv_file` lets the user open, save or choose a folder. It asks before a file is replaced and returns a complete path. You lend it memory for the names, 2 KB is enough for about 140.
- **A window opens maximized.** `kv_create` makes it so, with a frame and the given rectangle after Restore. Ctrl+R and the Window menu maximize, restore, size and minimize it. Place widgets with `KV_RIGHT` and `KV_BOTTOM` and they follow the edges; `KV_SIZE` tells the new size inside the frame if you need more than that. A small tool of fixed size uses `kv_create_flags` with 0.
- **Menus:** `kv_menu` puts up to six menus into the bar while the window is in front. They are one constant string made with `KV_ITEM`. A choice, by mouse or shortcut, arrives as `KV_MENU` with your command. `kv_item` grays or marks one line. The right mouse button in the window opens the first menu at the pointer, so put there what can be done with a selected row.
- **Dialogs:** `kv_alert`, `kv_prompt`, `kv_choice`, `kv_file` and `kv_progress` open a window, wait and return the answer. Only those that you call are linked. Set `kv_others` to a function that answers events of your other windows meanwhile, above all `KV_NEED_ROWS`.
- `kv_get_text` reads a text field. KView handles its keys, and tells every change with `KV_CHANGED`. Selecting, Ctrl+A, Ctrl+C, Ctrl+X and Ctrl+V work in every field without the program, and come before menu lines with the same keys.
- **The clipboard** is one text for all programs, at most 8176 characters. Include [`kos/clip.h`](../user/sdk/include/kos/clip.h): `clip_write` copies, `clip_read` and `clip_length` paste. Your own menu needs the lines Cut, Copy and Paste, as in the [editor example](../user/sdk/examples/editor.c). Full-screen programs can use the same calls. The text outlives the program that copied it and ends with the desktop. Without a desktop the calls return `-KOS_ENOENT`.
- `kv_start` lets KView open a program by its path, with arguments. Only KView can give the screen away. The [file browser](../UserSoftware/KFiles/README.md) opens files this way, and is an example of a larger program with several windows.
- `KV_FOCUS`, `KV_MOVED`, `KV_SIZE` and `KV_CLOSE_REQUEST` tell the latest state. A program that is busy for a while gets no backlog.

### Wait for work without polling

Use a local [wait token](../user/sdk/include/kos/process.h) in the main flow of a foreground or background job. Observe first, test application state and pass that **same** token when arming. For example, a program with a subscribed timer and a callback that sets a volatile byte can use the following loop, even without standard channels.

```c
struct kos_wait_token token;
for (;;) {
    int rc = kos_observe_events(&token);
    if (rc < 0) return rc;
    if (fired) break;
    rc = kos_wait_events(&token);
    if (rc < 0) return rc;
}
```

A callback that runs after observation invalidates this arm, even when it has already returned and the timer has stopped. EVENTS sleeps indefinitely until a subscribed post. It requires a live subscription and enabled interrupts. Call outside callbacks. Stop the producer and unsubscribe before releasing its handle. See the [headless timer example](../tests/target/process/zwait.c).

Use `kos_observe_keys` and `kos_wait_keys` to include notifications, callbacks and input. Pass zero for standard input or a borrowed live direct keyboard tag. For a mouse client, use the same observation with `kos_wait_pointer`. Select a live mouse channel using `mouse_notify(handle, 1)` or let the first arm select the process's sole ordinary mouse channel. A missing or ambiguous selection gives `-KOS_EINVAL`. A competing claim or another process's read gives `-KOS_EBUSY`. Opening a channel alone does not request notification. To stop, call `mouse_notify(handle, 0)` and switch to keyboard waits, or close the channel. A later POINTER arm can claim it again. Success acknowledges the logical claim even when hardware service needs a retry. Observe before testing the application predicate, then arm with the unchanged token. After every wake, sample the mouse in the calling program. A wait leaves controller input intact.

A level-77 controller signals movement, wheel activity and button changes. Earlier controllers require a three-tick (19.2 ms) mouse poll. The shared keyboard and level-77 recovery policy retries after 64 ticks (409.6 ms), or 16 ticks (102.4 ms) after a HID failure, during backoff or without a probeable route. A healthy POINTER retry restores controller notification settings and can leave the caller asleep. Input readiness is checked every eligible 6.4 ms tick. These intervals exclude scheduling and driver delays. On a wake, check the decoder again. A competing reader can take the byte. For notifications alone pair `kos_observe` with `kos_wait_signal`, or use `kos_wait_input` to add standard input and the same keyboard retry. Program-level `idle()` still halts the current runnable process. The [ABI table](abi.md#process-operations) lists the matching pairs and token lifetime.

Within a process, the application should still explicitly close resources in a useful order. A reader borrows its backing file or resource; a view depends on its object; a player may retain a reader and callback closure; an exclusive graphics or sound session controls a shared peripheral. Close dependents before owners and stop asynchronous delivery before retiring its state. Process teardown is a final ownership boundary, not a replacement for checking errors at the point that the application can still report or recover from them.

### Sharing one page between programs

[kos/xmem.h](../user/sdk/include/kos/xmem.h) declares `xpublish`, `xopen` and `xwithdraw` (backed by [XMEM_NAME](abi.md#publication-request) in [abi/kos/xmem.h](../abi/kos/xmem.h)). One program allocates an 8,192-byte runtime object, initializes **every byte** of the page, and names it. Another acquires the same physical page by that name and maps it in a DATA zone of its own. Neither needs the other's handle or logical address.

Track ownership, mapping and publication as separate states, invalidate any cached pointer before teardown begins, and clear each state only after its kernel call returns `0` so a failed teardown can resume without repeating a completed step:

```c
/* Publisher: initialize all 8,192 bytes before discovery, and track
 * owned / mapped / published states independently for safe teardown. */
struct shared_pub {
	int handle;
	struct kview view;
	volatile unsigned char *ptr;
	unsigned char owned, mapped, published;
};

static int pub_teardown(struct shared_pub *p)
{
	p->ptr = (volatile unsigned char *)0;  /* invalidate before teardown */
	if (p->published) {
		if (xwithdraw("mixer", (unsigned int)p->handle) != 0)
			return -1;
		p->published = 0u;
	}
	if (p->mapped) {
		if (vclose(&p->view) != 0)
			return -1;
		p->mapped = 0u;
	}
	if (p->owned) {
		if (xfree((unsigned int)p->handle) != 0)
			return -1;
		p->handle = 0;
		p->owned = 0u;
	}
	return 0;
}

static int pub_start(struct shared_pub *p)
{
	unsigned int i;

	if (p->owned || p->mapped || p->published)
		return -1;
	p->handle = xalloc(8192u, 0u);
	if (p->handle <= 0)
		return -1;
	p->owned = 1u;
	if (xview((unsigned int)p->handle, 0ul, 8192u, ZONE_WIN, &p->view) != 0 ||
	    vopen(&p->view) != 0) {
		(void)pub_teardown(p);
		return -1;
	}
	p->mapped = 1u;
	p->ptr = (volatile unsigned char *)p->view.ptr;
	for (i = 0u; i < 8192u; ++i)
		p->ptr[i] = 0u;        /* initialize all 8,192 accessible bytes */
	if (xpublish("mixer", (unsigned int)p->handle) != 0) {
		(void)pub_teardown(p);
		return -1;
	}
	p->published = 1u;
	return 0;
}

/* Client, in its own process */
shared = xopen("mixer");
if (shared > 0) {
	if (xview((unsigned int)shared, 0ul, 8192u, ZONE_WIN, &view) == 0 &&
	    vopen(&view) == 0) {
		volatile unsigned char *p = (volatile unsigned char *)view.ptr;
		/* ... validate record version/length/sequence/completion ... */
		p = (volatile unsigned char *)0;
		if (vclose(&view) == 0)
			(void)xfree((unsigned int)shared);
	} else {
		(void)xfree((unsigned int)shared);
	}
}
```

While the views are open, loads and stores go straight to the page without a kernel call, IPC or mapper update. The programs must agree on the record layout, validate version/length/sequence/completion, and commit completion last. Repeated `xopen` calls return the same live handle for that publication. Each successful open requires one successful `xfree`. A failed release consumes no acquisition. Discard the handle after the last successful release. A child must open the name itself. A missing name gives `ENOENT` both before publication and after the publisher has gone, so a client needs its own retry or exit rule. Publication has no effect on standard channels or redirection. The [memory manual](memory.md#whole-page-publication) describes withdrawal, reuse and limits. Programs that do not call these functions link none of their code.

## Placement and callbacks

### Declaring zones

| Directive | Placement contract |
|---|---|
| `ZONES=name=FIRST+COUNT[/code\|/data]:...` | Declares up to four disjoint runs in logical pages 1–6. DATA is the default use; ids follow declaration order. |
| `OVERLAYS=name@zone:...` | Declares named CODE segments in CODE zones. |
| `DATASEGS=name@zone:...` | Declares bound data segments. An item targeting a CODE zone is a data-only CODE segment and follows CODE activation rules. |
| `BLOBS=file:...` | Declares unbound DATA payloads, accessed by object handle rather than a reserved zone. |
| `PLACE=module=segment` | Pins a source or library member to a named segment or `permanent`. |
| `PERMANENT=source:...` | Keeps the selected sources and their call closure permanent. |
| `PRIVATE=source:...` | Keeps designated CODE-segment sources' data/constants with their segment and rejects outside references. |
| `DISPLAY=full` | For a program that opens the display itself without `gfx` or `ui` in `LIBS`. The desktop then steps aside for it. Other programs with the console or with windows are [marked](exe-format.md#segment-and-residency-rules) as able to start below the menu bar. |
| `HEADROOM=N` | Leaves the configured number of permanent bytes unused during placement. |
| `STACK_TOP=address` | Sets the stack's exclusive top in permanent memory; image and BSS must fit below the stack. |

Some libgfx members pass addresses of their own data or constants to other members; for example, `gfx_font` passes its tables to `v9958_io`. With either `PLACE=` or `PRIVATE=`, the receiving member must be permanent or share the owner's segment. The placer arranges this for unpinned members and refuses contradictory pins, naming both members. Segments in different zones do not conflict.

Generated `zones.h` names zone ids, bases, sizes and uses, plus segment ids. The [program rule](../mk/kos.mk) defines exact accepted syntax. The [EXE format](exe-format.md) defines encoded records and entry/stack exclusions.

### Callback and view placement rules

Event/callback closure must stay permanent unless the specific callback metadata proves a shared CODE placement. An event handler cannot invoke CODE veneers.

View preparation, opening, closing and release are separate operations. For runtime objects, `xfree` returns `EBUSY` while any view is open; loader segments refuse individual free and release at exit. Keep arithmetic/counts and NUL scans within their public contracts.

### Choosing what to place permanently

Begin by identifying the instructions and data that have to remain visible under every mapping the program uses. The entry and stack are obvious examples. Less obvious are an event handler's call graph, a player's tick tables, the code that opens and closes a view, and the data referenced by a function pointer invoked during a crossing. Treat these as a closure rather than marking only the handler's entry symbol permanent.

Then identify work that runs in bounded, synchronous phases: an infrequently used decoder, import operation or command-specific implementation. Such code is a candidate for a CODE segment provided its call/return and data references obey the placement contract. Large assets can be represented as DATA segments or XMEM objects and accessed through bounded views or copies. The object may outlive any particular view and may be accessed without reserving a logical window for its full size.

A useful debugging question is not simply "where did the linker put this function?" but "which map will be active when this function reads that datum or returns to its caller?" A pointer-member table that the placer cannot see may otherwise cause code to look correct in the home image but fail after a segment change. The placement report and the generated zone definitions give concrete evidence of the intended arrangement.

### Callback and stream scheduling

An application with a foreground event loop can periodically process input, draw bounded regions and service a streaming player. Timer events can advance the player's permanent resident tick closure; source reads and decoding that might block remain foreground work. This allows music to continue while the application performs ordinary operations, but it is not a guarantee of playback during an arbitrarily long redraw or synchronous child execution.

Before introducing callbacks into an existing application, identify its shared scratch and libraries that assume serialization. A callback must not independently reuse an interrupted FILE cursor, TUI model, graphics upload state or request scratch without a contract that makes the operation safe. The event mechanism preserves the continuation and certain designated SDK state; it does not make every library reentrant. The [audio](snd-sdk.md) chapter provides a concrete producer/consumer example and the [ABI](abi.md) describes the underlying crossing.

## Sound phrases and standalone authoring

The SDK distributes `libsnd.lib`, `kos/snd.h`, four sound examples and three
standard-library-only Python authoring tools in `tools/snd`. In `examples`,
`make snd-notes snd-ztr-file snd-ztr-kres snd-zvg` builds the programs and
`make snd-assets` converts the shipped CSM/Furnace sources. Each example's README
has its card command and source lifetime rules. See [snd-sdk.md](snd-sdk.md) for
the phrase parser/compiler, caller-buffer ownership, timing/capacity acceptance,
and [CSM language](csm-language.md) for host authoring.

Parser and compiler are separate archive members. A manual-only application
extracts neither. Event arrays are foreground compiler inputs and can be reused
after compilation returns. Only the compiled playback program stays resident and
immutable through explicit stop/silence/close. Compilation
is foreground work; only the existing assembly bytecode engine runs per tick.

## Reporting failures

Failed calls can retain partial buffers/output or local state; see [files](filesystem.md), [graphics](gfx-sdk.md), [KRES](kres-sdk.md), [audio](snd-sdk.md) and [TUI](tui-sdk.md). Some SDK cleanup paths discard provider/refusal status. Check the result of the operation that requests the work, and use explicit flush, completion or close results wherever the API exposes them. Cleanup that discards a status cannot confirm that operation succeeded; a failure occurring only during such cleanup may not be observable by the application. Once local state is discarded, the library cannot retry or reconstruct the operation on the application's behalf.

Formatting temporary bounds, unbounded string scans, input numeric wrap and narrowed handles/coordinates remain caller constraints on the Z80 target.

Unbound segment image+BSS is at most 65535 bytes under packer admission, with nonempty host payload and row/object/page availability constraints. Bound segments also fit their zones. Runtime success does not follow from satisfying only a format maximum.

## Program and stream budgets

Permanent capacity, declared zones, finite page/object/view/activation pools, private stack and library BSS all constrain a program. The placer leaves configured headroom and emits a plan on refusal. No complete application timing or stack maximum follows from library reservations or default stack options.

Stream planning APIs report configuration/measurements; chosen rates, worst foreground pause and producer slack determine safe buffering. No universal uninterrupted-audio or frame-rate promise applies.

## Implementation locator

[Rules](../mk/kos.mk) · [In-tree SDK wrapper](../user/sdk/exe.mk) · [Placer](../tools/exeplace.py) · [EXE packer](../tools/exepack.py) · [SDK packer](../tools/sdkpack.py) · [Emulator runner](../tools/exerun.py) · [Startup](../user/sdk/src/crt0.asm) · [Veneers](../user/sdk/src/vcall.asm) · [ABI](abi.md)

## Further reading

[Application and build guide](development.md) · [Tutorials](tutorials.md) · [Driver guide](driver-development.md) · [Architecture](architecture.md) · [Memory](memory.md) · [EXE](exe-format.md) · [Files](filesystem.md) · [Graphics](gfx-sdk.md) · [Audio](snd-sdk.md) · [TUI](tui-sdk.md) · [Resources](kres-sdk.md)
