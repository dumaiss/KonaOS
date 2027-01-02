# KonaOS architecture

Targets: Zephyr-80 (Z80 at 10 MHz, mapped SRAM);
Toolchain: SDCC 4.5 (sdcc, sdasz80, sdldz80), GNU Make, Python 3

This document explains how KonaOS works: how it starts, uses memory, runs programs and talks to the hardware. The reading map proceeds from system mechanisms and formats to application SDKs and their formats, then development and diagnostic guides:

| Document | Subject |
|---|---|
| [memory.md](memory.md) | Logical and physical memory, DAT contexts, residency, views, activations and resource budgets. |
| [boot.md](boot.md) | Reset, ROM-to-SRAM bootstrap, recovery-store loading, driver initialization and program launch. |
| [abi.md](abi.md) | entry points, register conventions, argument records, errors, events and real-time ownership. |
| [devices.md](devices.md) | Resident drivers, typed protocols, synchronous IPC, bootstrap services and device ownership. |
| [vfs.md](vfs.md) | Namespace routing, providers, paths and process-local handles. |
| [filesystem.md](filesystem.md) | File and directory operations, filesystem behaviour and reader interfaces. |
| [personalities.md](personalities.md) | Whole-machine takeover, destination image requirements and compatibility boundaries. |
| [exe-format.md](exe-format.md) | executable records, primary images, CODE/DATA segments, zones and loading. |
| [module-format.md](module-format.md) | Linked driver bindings, dependencies and publications. |
| [romfs-format.md](romfs-format.md) | Recovery-store records, directory validation and physical-page layout. |
| [sdk.md](sdk.md) | program structure, public SDK interfaces, library selection and the standalone SDK. |
| [gfx-sdk.md](gfx-sdk.md) | Graphics ownership, drawing, image transfer and backend constraints. |
| [snd-sdk.md](snd-sdk.md) | Sound programming, streaming, tick processing and real-time output. |
| [csm-language.md](csm-language.md) | CSM score syntax, semantics and compilation model. |
| [ZTR-Format.md](ZTR-Format.md) | ZTR music records, patterns, instruments and playback data. |
| [tui-sdk.md](tui-sdk.md) | Text UI programming, rendering and widget interfaces. |
| [kres-sdk.md](kres-sdk.md) | Named resource loading, reader integration and resource lifetimes. |
| [kres-format.md](kres-format.md) | KRES container records and storage layout. |
| [app-sdk.md](app-sdk.md) | Programs with their resources in one file. |
| [ui-sdk.md](ui-sdk.md) | Drawing and interaction for programs that have the whole screen. |
| [loader.md](loader.md) | The boot loader, updates and the flash layout. |
| [settings.md](settings.md) | Values that survive a reset, and their place in flash. |
| [user-guide.md](user-guide.md) | Working at the machine: desktop, files, shell. |
| [development.md](development.md) | Application and kernel build workflows, execution, debugging and prerequisites. |
| [driver-development.md](driver-development.md) | Implementing, packaging and integrating a resident driver. |
| [tutorials.md](tutorials.md) | Worked application examples using the SDK and system services. |
| [kimg-quality.md](kimg-quality.md) | KIMG conversion choices and image-quality evaluation. |
| [monitor.md](monitor.md) | monitor commands, diagnostics and the boundary of safe inspection. |

The source is the final reference when a detail is unclear. This overview connects the main ideas; the guides explain each subsystem and file format, and the public headers give the API signatures.

Start with the [address translation example](#2-how-a-logical-address-reaches-memory) and [reset sequence](#3-from-reset-to-the-first-program) for the machine foundations. The [child lifecycle](#5-from-shell-to-child-and-back), [syscall crossing](#6-crossing-into-the-nucleus) and [view examples](#7-objects-views-and-code-activations) follow one running program. The [reading map](#19-glossary-and-reading-map) indexes the detailed references.

## 1. Purpose and principles

### 1.1 What KonaOS is

KonaOS runs trusted programs on the **Zephyr-80**, a Z80 machine with an LS612 dynamic address translator (DAT). A timer can preempt an application. Kernel and provider calls run to completion. Drivers, programs and the operating system share the machine without a memory-protection boundary.

The system lets programs use files, devices and more physical memory than the CPU can address at once. Consider the shell launching a picture viewer. The shell asks the system to load the program by name; the viewer opens a file, acquires the display and streams pixels to video RAM. When it exits, the shell continues at the call that launched it. The application uses these services without knowing where the filesystem provider resides or how the nucleus restores its mapping after a call.

```mermaid
flowchart TB
    Host["Host tools"] -->|"Place code, resolve dependencies, pack images"| ROM["Boot ROM"]
    ROM -->|"Bootstrap and ROMFS"| Nucleus["Nucleus: processes, maps, namespace"]
    App["Shell or application"] --> Wrappers["SDK wrappers"]
    Wrappers -->|"Common entry"| Nucleus
    Nucleus --> Recovery["Recovery files"]
    Nucleus -->|"Service dispatch"| Drivers["Resident drivers"]
    Drivers --> Hardware["Hardware"]
    App --> SDK["SDK rendering and playback"]
    SDK -->|"Exclusive device access"| Hardware
```

The nucleus owns shared mechanisms: process and page ownership, address-space transitions, service dispatch, namespace routing and resource bookkeeping. Drivers implement device behaviour through typed protocols. SDK libraries provide application-facing operations, including rendering and playback policies that need not occupy resident nucleus space. Host tools prepare and validate the executable and system layouts these components use.

Compatibility environments such as CP/M do not define the kernel. The [personality takeover](personalities.md) transfers control to a caller-prepared eight-page image without returning to the parent. Takeover supplies neither a managed, returning CP/M environment nor its filesystem bridge.

### 1.2 Design principles

1. **KonaOS owns the machine while the system is running.** The nucleus sets up CPU and interrupt state, page-zero entries, DAT mappings, transition stacks and entry paths into resident code. Programs and drivers use their defined interfaces rather than depending on private kernel layouts. For direct device access, a program first asks the system for ownership, then lets its SDK backend operate the hardware. Programs are trusted to follow these rules; there is no hardware sandbox.
2. **Precompute work when the host has the necessary information.** Driver placement, endpoint numbering, dependency resolution, device publications, executable geometry and recovery-store layout are prepared and checked during the build. At runtime, the target checks what it loads, allocates resources and sets up mappings. Doing the planning on the host keeps this work manageable on the Z80. If initialization fails partway through, some resources or services may already be in place.
3. **Build mechanisms for the execution model the machine actually uses.** A scheduler chooses among ready processes, up to 32 of them. Synchronous launch uses a child wait and a saved application continuation. Typed endpoints and IPC provide modular interfaces across changing mappings. IRQ, NMI and event paths still require explicit rules for shared state, reentrancy, stacks and code visibility.
4. **Keep track of resident memory.** KonaOS divides nucleus code among fixed regions, mapped CODE groups and common memory; resident drivers use prepared CODE views and canonical DATA objects. [Residency configuration](../config/residency.json), the linker and host tools check that each part fits in its assigned space. Common memory holds only code and state that must survive mapping changes. Capacity decisions follow these regions and their measured use. See [memory and residency](memory.md) for the actual budgets.
5. **Keep the simple program model simple.** A process has seven primary 8 KiB pages below the shared common page, less those it declares as zones. A program that fits its primary image need not declare zones, open extended-memory views or enter additional CODE segments. Programs that use those facilities explicitly accept their placement, lifetime and permanent-stack constraints. The [EXE format](exe-format.md) defines the startup, image, BSS and stack reservations within that address space.
6. **Platform describes the machine; executable components operate it.** Machine constants and build configuration belong in `platform/zephyr80/`. Bootstrap code belongs in `boot/`, mapping and execution mechanisms in `kernel/`, and active device behaviour in `drivers/`. A mechanism remains kernel code even when it is specific to the Zephyr-80.
7. **The ABI is separate from the compiler ABI.** selectors, argument records, registers and errors are defined by KonaOS. SDK glue translates ordinary C calls into that [ABI](abi.md); SDCC's calling convention alone is not the operating-system interface. Internal C calls and explicitly defined driver bootstrap callbacks have their own calling conventions.
8. **The early serial console remains available independently of drivers.** It provides the diagnostic path for boot, panics and failures of the normal console. It must work before the driver and namespace environment exists, so it does not depend on ordinary console bindings.
9. **Keep the pieces in agreement.** Callers, file-format tools and loaders need to agree on the interfaces they share. The documentation describes those same interfaces, so programs and drivers can be built separately without depending on private implementation details.

### 1.3 Source tree and ownership

The table identifies both implementation responsibilities and the boundaries between their owners.

| Source path | Responsibility | Ownership rules |
|---|---|---|
| [boot/](../boot/) | Reset, ROM-to-SRAM copy and kernel handoff. | Owns execution before the kernel environment exists. |
| [kernel/](../kernel/) | Nucleus mechanisms and subsystem initialization. | Owns OS mechanisms, including Zephyr-specific mechanisms; hardware constants remain platform data. |
| [kernel/include/](../kernel/include/) | Nucleus-private headers. | Private to nucleus implementation; not an application or driver API. |
| [kernel/driver/](../kernel/driver/) | Resident-driver loading and bootstrap services. | Owns the nucleus side of driver loading and bootstrap services; device behaviour belongs to the driver. |
| [kernel/event/](../kernel/event/) | Deferred process-event delivery. | Owns event-delivery machinery; device-specific event production belongs to drivers. |
| [kernel/ipc/](../kernel/ipc/) | The RST 20h channel gate, endpoint dispatch, nested calls and the request-token copy services. | Owns the channel, request and buffer mechanisms; providers implement protocol operations. |
| [kernel/irq/](../kernel/irq/) | Interrupt entry, dispatch and source control. | Owns interrupt entry and dispatch; drivers handle their devices after dispatch. |
| [kernel/lib/](../kernel/lib/) | Small shared nucleus helpers. | Shared nucleus implementation support, not a public SDK interface. |
| [kernel/memory/](../kernel/memory/) | DAT mapping operations, page allocation and copying, native crossing gates, prepared views and CODE activations. | Owns safe mapping transitions, including instruction and stack reachability. Nucleus assembly uses [map_ops.inc](../kernel/memory/map_ops.inc) for its mapping operations. |
| [kernel/process/](../kernel/process/) | Process records, executable preparation and launch. | Owns process resources and saved execution continuations. |
| [kernel/romfs/](../kernel/romfs/) | Recovery-store reading and page-copy staging. | Owns the target recovery-store reader; binary records belong to `formats/include/`. |
| [kernel/runtime/](../kernel/runtime/) | Compiler helper routines. | Owns nucleus compiler support; compiler conventions do not define the ABI. |
| [kernel/syscall/](../kernel/syscall/) | entry gate and syscall bodies; kernel/syscall.c owns selector dispatch. | Owns the nucleus implementation of calls; their public interface is defined in `abi/kos/`. |
| [kernel/vfs/](../kernel/vfs/) | Namespace routing, providers and local handles. | Owns namespace and handle mechanisms; device and filesystem providers own their operations. |
| [drivers/](../drivers/) | Resident device implementations and driver-private state. | Owns device initialization, register programming, polling, protocol operations and device-private state. Drivers cannot depend on nucleus-private headers or a sibling driver’s state. |
| [drivers/include/](../drivers/include/) | Shared driver bootstrap API and protocol support. | Defines shared driver interfaces; it does not expose nucleus-private implementation. |
| [drivers/runtime/](../drivers/runtime/) | Shared driver runtime. | Shared driver implementation support; individual device state remains with its driver. |
| [abi/kos/](../abi/kos/) | Canonical public ABI headers shared by the nucleus, drivers and SDK. | One canonical public ABI shared by the nucleus, drivers and SDK. |
| [formats/include/](../formats/include/) | EXE, MOD and ROMFS binary records. | Owns binary records shared by format producers and consumers. |
| [platform/zephyr80/](../platform/zephyr80/) | Machine constants and build configuration. | Constants and configuration only: ports, masks, regions, IRQ wiring and build variables. No C or assembly implementation or instruction-emitting macros. |
| [platform/zephyr80/public/](../platform/zephyr80/public/) | Hardware definitions available to drivers. | Driver-visible machine definitions; active device behaviour belongs in `drivers/`. |
| [platform/zephyr80/private/](../platform/zephyr80/private/) | Nucleus-only machine definitions. | Nucleus-only machine definitions; safe mapping routines remain kernel code. |
| [systems/](../systems/) | System-image selections and boot policy. | Owns image composition and boot-policy selections, not subsystem implementation. |
| [config/](../config/) | Residency and SDK configuration. | Owns build-time residency and SDK configuration. |
| [config/residency.json](../config/residency.json) | Kernel placement declarations. | Owns object and area placement. The kernel link derives addresses from compiled contributions. |
| [mk/kos.mk](../mk/kos.mk) | Application build rules shared with the standalone SDK. | Owns the application build rules used both in-tree and by the standalone SDK. |
| [user/](../user/) | Shell, monitor and program support. | Programs use public interfaces and their own libraries; kernel and driver private headers are not application APIs. |
| [user/sdk/](../user/sdk/) | Public libraries, headers, template and examples. | Owns application-facing wrappers and libraries; ABI declarations remain in `abi/kos/`. |
| [UserSoftware/](../UserSoftware/) | Applications and their host-side asset tools. | Applications use public interfaces and their own libraries; application-specific host tooling stays with its application. |
| [tools/](../tools/) | Host placement, packing, validation and support tools. | Owns host-side preparation and validation; target execution belongs to boot, nucleus, drivers and programs. |
| [tests/](../tests/) | Host tests, simulator support and target fixtures. | Owns validation fixtures and test support; these are not production interfaces. |

| Audience | Shared include roots |
|---|---|
| Nucleus | `abi`, `kernel/include`, `drivers/include`, `formats/include`, `platform/zephyr80/public`, `platform/zephyr80/private` |
| Drivers | `abi`, `drivers/include`, `platform/zephyr80/public` |
| Programs | `abi` and the SDK include root |

The build adds each component's local and generated include paths where needed; applications may also select explicit library include roots. Those additions do not grant access to another component's private implementation. The [platform configuration](../platform/zephyr80/config.mk), [Makefile](../Makefile) and [application rules](../mk/kos.mk) define the actual compiler inputs.

### 1.4 Toolchain

The nucleus, resident drivers and programs are built with SDCC for the Z80, assembled with `sdasz80` and linked with `sdldz80`. GNU Make orchestrates the build; Python 3 tools resolve placement and dependencies, pack images and check their geometry. Nucleus and driver compilation favours code size. Target code is freestanding: it uses the project's startup, runtime support and libraries rather than a host operating system's C runtime. The SDK supplies its own console and file interfaces, including its stdio subset.

The core packing and placement tools use Python's standard library. Optional workflows have additional requirements: serial capture uses pyserial, some PCM conversions invoke FFmpeg, and source-reference generation uses Doxygen. The [development guide](development.md) covers build prerequisites and workflows; the [source-reference instructions](../tools/source-doc.md) describe `make source-doc`. The host tools are part of the system too: their placement decisions determine which code and data the target can reach while it runs.

### 1.5 The design problem

The central difficulty is not simply how to attach more memory to an eight-bit computer. It is how to make that memory useful to independently developed programs without asking each author to understand the wiring of the mapper, the placement of every driver, or the private state of the kernel. An application that opens a file needs the identity of that file and a way to transfer its contents. It does not need to know which physical pages contain the filesystem provider or how to get back from those pages after the operation.

KonaOS therefore distinguishes the mechanism that establishes an execution environment from the interfaces used inside that environment. Address translation, process ownership and context restoration are nucleus mechanisms. A device's protocol describes the useful work that can be requested of its provider. An SDK library can then turn that protocol into a more convenient programming interface, or perform work locally when involving the nucleus would be unnecessary.

There is another consequence of this division: the appropriate unit of work is not always the system call. Drawing a line or advancing a music stream may involve many small hardware operations. Once a program owns a device, its library can use the direct-access interface for those operations without repeatedly entering the nucleus. The system handles ownership; the library handles the time-sensitive port operations.

The distinction between preparation and execution recurs throughout the design. The host prepares a linked executable; the loader establishes its backing pages; the running application enters a prepared CODE segment. A driver is selected and its dependencies resolved when constructing the system image; its endpoints are installed at boot; a later request uses an already established service. Each stage performs the work for which it has the best information. On a small machine this is both a memory-saving technique and a way to make the runtime behavior easier to reason about.

The following chapters trace those ideas from reset through ordinary application execution. The detailed subsystem manuals develop the same mechanisms with their specific constraints and interfaces.

## 2. How a logical address reaches memory

The CPU puts a 16-bit address on its bus. With translation enabled, the top three bits select one of eight logical regions, and the low thirteen bits give a byte offset within an 8 KiB page. The LS612 dynamic address translator (DAT) supplies the physical page number. For example, a fetch at `6123h` uses entry 3 and offset `0123h`. Changing just entry 3 can make that instruction fetch entirely different bytes.

```mermaid
flowchart TB
    subgraph Contexts["Logical address spaces"]
        direction LR
        System["System context<br/>0000h–1FFFh: system/lent page 0<br/>2000h–5FFFh: fixed nucleus<br/>6000h–9FFFh: prepared CODE or transient copy<br/>A000h–BFFFh: prepared DATA5 or copy source<br/>C000h–DFFFh: prepared DATA6 or copy destination<br/>E000h–FFFFh: common page FFh"]
        Working["Working context<br/>0000h–1FFFh: process low page<br/>2000h–5FFFh: primary or zone<br/>6000h–9FFFh: primary or zone<br/>A000h–BFFFh: primary or zone<br/>C000h–DFFFh: primary or zone<br/>E000h–FFFFh: common page FFh"]
    end
    classDef addressMap text-align:left,white-space:nowrap,min-width:340px;
    class System,Working addressMap;
    System --> DAT["LS612 DAT<br/>Selected context translates each logical region"]
    Working --> DAT
    DAT --> ROM["Physical pages 00h–3Fh<br/>512 KiB ROM"]
    DAT --> PMA["Physical pages 40h–7Fh<br/>Absent PMA"]
    DAT --> SRAM["Physical pages 80h–FFh<br/>1 MiB SRAM"]
```

The DAT holds both sets of eight entries. Selecting a context changes which eight are used together. Editing an entry changes the page visible in that region when its context is selected. Both contexts keep their highest region on the same SRAM page. A gate executing there can switch contexts and still fetch its next instruction. Low page-zero stubs at the Z80's fixed entry addresses forward system calls, view changes and NMI into code that survives the transition. The remainder of the two address spaces can serve substantially different purposes.

Each process has a **home image**, the list of its seven primary pages followed by common. A page under a zone names a ROM page instead of memory. An active zone can temporarily replace some entries. The system context can likewise lend page zero, select a prepared CODE view, run a driver or expose source and destination pages for copying. A copy across a physical page boundary must advance to the next page from the owner's list. Adjacent logical bytes need not belong to adjacent physical pages.

Software mirrors record the intended DAT entries. A mapper writes the mirror **before** issuing the corresponding hardware OUT. An NMI can fall between those instructions, so matching mirrors do not necessarily mean that the pending hardware write has happened. Partial changes invalidate the identity used to skip redundant full working-image loads. Once all entries are written, the loader can record which image is in place. Even a correct final map is unsafe if the transition temporarily removes the executing instruction, a datum needed for the next step, or the stack holding the return address. The design of every gate follows from that constraint.

### Mapper programming and control

The mapper occupies low I/O ports `00h–0Fh`. I/O A15 distinguishes entry access (clear) from control access (set), while the control register responds only at low byte `0Fh`. A8–A14 are ignored by the DAT address decode.

| Access | Meaning |
|---|---|
| Low ports `00h–07h`, I/O A15 clear | Write system entries 0–7. |
| Low ports `08h–0Fh`, I/O A15 clear | Write working entries 0–7. |
| `BC=800Fh`, `OUT (C),A` | Write the memory-control byte. |

Each entry contains a full-byte physical page number `00h–FFh`, carried on D0–D7. The low port byte selects one of the sixteen entries when A15 is clear. A15 set together with low port byte `0Fh` selects the control register; other A15-set mapper-slot writes have no effect. For `OUT (C),A` entry writes, B’s bit 7 must be clear; its lower seven bits do not select physical-page aliases. DAT entry writes and control writes therefore use distinct A15 decode paths. `0F0Fh` still writes entry 15 even with B=C; `800Fh` writes control. `OUT (n),A` drives A on the high address byte, so it cannot generally program an eight-bit entry independently of A15. No extra mapper ports are required.

| Control bit | Meaning |
|---|---|
| 0, `DAT_BANK` | 0 selects system; 1 selects working. |
| 1, `MAP_ENABLE` | 0 selects the pass-mode ROM view; 1 enables translation. |
| 2–7 | Reserved; write zero. |

Mapped system and working control values are therefore `02h` and `03h`. Selecting a context does not rewrite its eight entries. Pass mode exposes the first 64 KiB of ROM independently of DAT contents; ROM writes do not create a writable shadow. Reset can consequently start without assuming any power-on entry values.

The nucleus uses [map_ops.inc](../kernel/memory/map_ops.inc) for mapping operations and the [platform constants](../platform/zephyr80/public/hardware.h) for register values. Hardware readback is not required. After SRAM initialization, every write updates its software mirror before OUT; a working-entry change also obeys the cached-image invalidation rules. These operations do not implicitly disable interrupts. Their callers mask interrupts where needed and keep code, data and stack reachable. NMI handlers never program the mapper. Applications use views and CODE activations rather than depending on mapper ports or physical page numbers.

### 2.1 The CTC and its port map

The Z80 counter/timer circuit (CTC) has four physical channels. Its channel-select wiring is crossed: CS0 (pin 18) connects to address bit A1, and CS1 (pin 19) connects to A0. The selected channel is therefore `A0 × 2 + A1`; its port is not simply `40h + channel`.

| Physical channel | Port | CLK/TRG input | Current use |
|---|---|---|---|
| 0 | `40h` | 1.8432 MHz | Port used to set the CTC's shared IM2 vector base; channel timing is not claimed by production drivers. Selected target tests program it. |
| 1 | `42h` | 3.6864 MHz | Not programmed by production drivers; reset during whole-machine takeover. |
| 2 | `41h` | 7.3728 MHz | Resident TIMER driver's periodic tick. |
| 3 | `43h` | 7.3728 MHz | Resident TIMER driver's event-deadline channel. |

The [platform hardware definitions](../platform/zephyr80/public/hardware.h) name each physical port separately as `KOS_CTC0_PORT` through `KOS_CTC3_PORT`. Code uses these names rather than deriving a port from a channel number. The physical channel also determines the interrupt vector. With the configured vector base `00h`, channel N supplies vector byte `2 × N`: channel 2 requests `04h`, and channel 3 requests `06h`. Writing `42h` while intending to configure channel 2 instead programs channel 1, which requests `02h`. Correct port selection is therefore part of correct interrupt routing.

The CLK/TRG frequencies in the table are external inputs, not the clock used by every timer configuration. The [timer bootstrap](../drivers/timer/timer_boot.c) puts channel 2 in automatically triggered **timer mode**, using the 10 MHz system clock with a divide-by-256 prescaler and time constant 250. Its nominal tick rate is `10,000,000 / 256 / 250 = 156.25 Hz`. Channel 3 uses the same system-clock prescaler for the final event-deadline stretch; the [timer implementation](../drivers/timer/timer.c) coordinates it with the periodic tick. Neither is the IOC's real-time NMI sample clock.

The TIMER driver claims the channel 2 and channel 3 IRQ sources through the driver API. The [nucleus CTC backstop](../kernel/irq/ctc.c) resets an unclaimed channel 0, 2 or 3 interrupt at its actual physical port. Its separate takeover helper resets all four channels because changing DAT mappings does not reset the CTC. These writes stop channels and disable their device interrupts; they do not themselves change CPU interrupt-enable state. [Interrupt dispatch](#10-interrupts-events-and-real-time-nmi) explains how an IRQ reaches the owning driver and restores the interrupted context.

### 2.2 The early serial console

The permanent diagnostic path uses **SIO0 channel B**, with data at `22h` and control/status at `23h`. Its 1.8432 MHz clock and asynchronous ×16 mode provide **115,200 baud, eight data bits, no parity and one stop bit (8N1)**. It uses polling and disables this SIO channel's interrupts; initialization does not change the CPU's interrupt-enable state.

[early_console_init](../kernel/early_console.c) writes the following bytes to control port `23h`, in order. Each register-select byte is immediately followed by its value.

| Register | Bytes written to `23h` | Effect |
|---|---|---|
| WR0 | `18h` | Reset channel B. |
| WR4 | `04h`, `44h` | Select ×16 clock, one stop bit and no parity. |
| WR3 | `03h`, `C1h` | Enable eight-bit reception; leave automatic modem gating off. |
| WR5 | `05h`, `EAh` | Enable eight-bit transmission and assert DTR and RTS. |
| WR1 | `01h`, `00h` | Disable channel interrupts. |

Transmit polls RR0 bit 2 (`04h`, TX empty). Each character gets at most `KOS_SIO_TX_TIMEOUT` (`FFFFh`) polling iterations; if readiness never appears, the character is silently dropped. There is no output buffer or returned delivery status. This prevents an endless transmit wait. The elapsed time still depends on interruptions during the polling loop. Transmission does not wait for CTS.

The receiver is enabled and RR0 bit 0 (`01h`) reports available input, but the early-console API itself exposes initialization, character output and string output only. Normal serial input belongs to other code; enabling reception does not create an early-console input service.

The [bootstrap](../boot/start.asm) initializes this console after establishing common SRAM, the DAT maps and a writable stack. The console code and diagnostic literals are placed in common memory, so the path remains reachable in both DAT contexts without a resident driver or namespace binding. Callers must still retain a usable stack, keep any supplied string mapped and serialize access to SIO register selection. It needs this setup before it can run; a personality that replaces the mappings must provide its own console path.

The early console remains the [panic output path](../kernel/panic.c) during ordinary operation. It provides a way to report driver and boot failures without depending on the services that failed; a stalled transmitter can still lose characters.

## 3. From reset to the first program

```mermaid
flowchart TB
    Reset["Reset: ROM in pass mode<br/>Fetch at zero; no usable SRAM stack"]
    Reset --> Translation["Enable translation<br/>Keep executing ROM page at logical zero"]
    Translation --> Copy["Copy ROM into SRAM<br/>Fixed nucleus, movable CODE and common image"]
    Copy --> Vectors["Build low vectors<br/>Construct writable system page zero"]
    Vectors --> Common["Jump into common SRAM<br/>Finish maps and mirrors; select system; set SP"]
    Common --> Runtime["Start C runtime<br/>Copy initialized data; clear designated BSS"]
    Runtime --> Nucleus["Initialize nucleus<br/>Reserve pages; initialize events, RT route and IRQs"]
    Nucleus --> ROMFS["Validate ROMFS<br/>Admit recovery directory before consuming it"]
    ROMFS --> Drivers["Process drivers.man<br/>Install linked bindings; publish services; run boot/init"]
    Drivers --> Root["Launch KView or the selected recovery program<br/>Enter process in its working map"]
```

Reset code disables maskable interrupts and stops the IOC real-time source. Even a subroutine call would push a return address, so the first stage works in registers without CALL or PUSH. ROM has no writable shadow. The bootstrap programs source and destination mappings and copies actual bytes into SRAM. It keeps its own fetch path on ROM until it can jump into the common SRAM image. From there it can replace low ROM with system page zero and establish a stack. Final common setup initializes all sixteen mirrors, including entries programmed before mirror storage was available. C startup clears the sections it owns. Individual subsystems must initialize their own common state.

Boot needs a filesystem before external storage has a driver. The image therefore carries an immutable ROMFS containing the driver manifest, modules and recovery programs. After validating its directory, the nucleus loads the required modules in build order. Once services are ready, the [launcher](boot.md#reset-to-launcher) starts KView or the recovery shell according to the system description and startup input.

A corrupt ROMFS or a required driver initialization failure stops normal boot. Polled serial output is available early enough to report these failures. Later, if the selected program fails to load, the launcher can try `/system/monitor.exe`. A successful monitor exit retries the configured program. Failure to load the fallback halts. Reboot requests reset from the IOC. An absent controller, conflicting RT ownership or a reset request that returns can produce an error.

## 4. Where nucleus and driver instructions execute

Fixed nucleus pages remain visible in the system context while the two middle regions change roles. Frequent crossing code, bookkeeping and operations that change the windows themselves belong here or in common. The native manager and diagnostic/RT policy use prepared CODE views. Each fixed gate admits the reachable stack and required views before selecting the callee, and restores the predecessor before resuming its caller. A pointer into a departing view loses its meaning during the call. Data needed across a crossing must be in stable storage. See [Memory](memory.md#native-manager-calls) for the mapped paths and remaining integration boundaries.

```mermaid
flowchart TB
    App["Application<br/>Working map; process SP"] --> Gate["Common gate<br/>Shared code and stack"]
    Gate --> Dispatch["Nucleus<br/>System context; fixed dispatch"]
    Dispatch --> PolicyGate["Fixed CODE gate"]
    PolicyGate --> Policy["Prepared nucleus group"]
    Policy --> PolicyReturn["Restore captured predecessor"]
    PolicyReturn --> Dispatch
    Dispatch --> Install["Admit required DATA and CODE<br/>Switch to fixed driver SP for outer call"]
    Install --> Driver["Resident driver dispatch"]
    Driver -->|"When needed"| Callback["Fixed/common callbacks"]
    Callback --> Driver
    Driver --> Restore["Restore predecessor mappings"]
    Restore --> Return["Shared return gate"]
    Return --> Resume["Application resumes<br/>Same map and SP"]
```

A driver endpoint selects a prepared CODE view in system entries 3 and 4. Its linked binding also selects any required canonical DATA in entries 5 and 6. Nested driver calls may reuse DATA already mapped by the caller. A call that needs to add a DATA page can do so only with its live stack in stable memory. The fixed callback table stays reachable during dispatch. Copy callbacks use a stable stack while they temporarily map source and destination pages, then restore the interrupted mappings.

The outermost driver call uses the fixed driver stack. IRQ handling has its own fixed ISR stack and a common transition area. A foreground process owns its permanent stack, including any retained event frame. These separate stacks allow the system to restore a suspended computation even when an intervening handler temporarily gives its old logical addresses another meaning.

## 5. From shell to child and back

A launch separates admission, loading and program entry. A caller that needs to keep handling input can resume its event loop after START. Synchronous SDK execution waits for completion.

1. START opens the source, validates the header, zones, segment table and byte ranges, and reserves all resources. It copies the caller’s arguments and channel choices before releasing the pathname workspace. Refusal unwinds the partial child.
2. The [policy service](../kernel/syscall/process_state.c) publishes the slot and generation. The child now owns the open executable and any reserved CODE descriptors. A held child keeps those resources until admitted by a blocking wait or discarded on parent exit.
3. The child runs the [loading loop](exe-format.md#admission-and-loading) under its normal scheduling level and exclusive rules. Every intermediate return is an ordinary scheduling boundary. Individual provider operations can take longer than a turn. The final gate either enters the program with its permanent stack or retires the child.
4. Exit releases the source if still held, channels, registrations, views, objects, real-time resources and pages. A waiting parent receives a complete [WAIT result](abi.md#process-operations) before callbacks resume. Otherwise one result remains until collection or parent loss. Admitted children survive their parent as orphans.

### What a suspended process retains

The nucleus provisions 32 aligned 256-byte records in one movable page and 32 independent CWD/origin pairs in a second. There is no other nesting limit on synchronous user execution. Each live application still needs seven primary pages, any segments and its own resources. These physical limits can stop a launch well before all 32 records are occupied.

[Context switching](../kernel/process/launch.asm) saves both register sets, SP, return kind, actual mapping and active event state directly into the record. The permanent stack keeps AF and PC. Home map and actual map may differ while a CODE activation or DATA view is visible. The four zone tops live in the process page. The common interrupt transition area contains only the current crossing. A waiting application retains no kernel call chain. The boot launcher keeps a separate SP, IX and interrupt state until the session drains.

### Scheduling and ownership

CTC2 ticks every 6.4 ms. Three ticks make one nominal 19.2 ms turn. Two interactive selections alternate with one background selection, round robin within each ready list. Empty levels donate turns. A newly ready process waits for the current turn to finish. The timer acknowledges an interrupt before another application can execute. A tick inside the nucleus records debt for a safe return. With one eligible application and no input sleepers the timer bypasses scheduling policy. With no runnable work the system uses an interruptible EI/HALT and checks the tick latch before sleeping again.

[The readiness leaves](../drivers/include/input_ready.h) test each active input route once per safe tick. A direct KEYS or POINTER arm validates its live keyboard tag, while a standard-input arm selects the actual input endpoint. The masked boundary borrows the driver state mapping and restores its predecessor. Empty samples bypass driver IPC, process save and policy. The FIFO releases the oldest matching waiter per sampled cause. A standard HID console also follows serial rescue, including a retained owner byte. A direct keyboard ignores rescue. Healthy keyboard routes retry after 64 ticks. HID faults, backoff and routes without a readiness probe use 16 ticks. POINTER uses the same keyboard intervals on firmware level 77 and a three-tick retry on older controllers. A healthy POINTER deadline without a ready cause requests mask reconciliation and keeps the subscription asleep. A client reads the report when it runs again.

The [selector](../kernel/process/launch.asm) can request one input service visit after it saves the outgoing process and publishes its subscriptions under DI. A shared high level can request this work even at idle. With the process and callback owner detached, the visit enables interrupts for the provider exchange. No driver runs on the timer ISR stack. The return path masks interrupts and reconciles levels, posted events and elapsed deadlines before selecting a process. Ticks during the exchange age waits without charging the next process's turn.

One generation-bearing ordinary mouse channel selects a foreground owner. Closing the tag, leaving normally and fault cleanup retire that claim before slot reuse. An exclusive chain parks the claim and disables mouse signalling. The controller retains deltas and button edges until a take. Restoring the claim checks pending activity before the next dispatch. A failed mask change remains on the same deadline list even with no client waiting. Expired retries are independent of list order. A child exit also wakes these waits. Readiness leaves the notification sequence unchanged.

KEYS, POINTER and EVENTS publish eligible subscriptions during the masked detach. The running owner and these sleeping owners earn pending counts. A post for a sleeper latches a policy visit and the pending count survives until delivery. Once the sleeper becomes ready, further off-CPU posts count as misses. Parked and other inactive owners also accumulate misses. Misses alone never wake a process. A retained pending count survives parking and is checked on unpark. EVENTS has no input route or retry and ignores explicit notification and child completion. The delivery path advances an owner-local 32-bit epoch when it selects a callback under DI. The epoch survives consumption of the pending count, protecting the [observe/check/arm sequence](abi.md#process-operations).

A driver post while arming a signal or input wait can leave a matching pending event at the final masked boundary. An enabled owner outside a handler becomes ready in that case, with its notification sequence unchanged. A masked continuation, an active handler and a wait for a specific child retain their predicates. Acknowledged timer and software returns check the pending hint after restoring the application mapping. Delivery from those returns uses EI/RET because no further hardware acknowledgement is due.

An exclusive launch parks unrelated ready lists and input probes. An exclusive parent may start children, but only a blocking direct-child wait admits one. Poll reports EHELD before admission. If the parent exits first, never-admitted children are discarded. Other exits and faults release exclusivity at the end of the chain. Interrupt service continues. **Use exclusive mode for sustained serial reception** because the serial driver is polled. Indefinite DI or an uncooperative exclusive program can still require reset.

The shell's ordinary external command path uses synchronous SDK execution. `bg /fs/WORK.EXE` requests a background native image or sealed APP without standard channels, and `jobs` lists the outstanding ones as running or held. `exclusive /fs/WORK.EXE` asks for foreground exclusivity. The shell checks job completion before sleeping and warns on exit with outstanding jobs. After printing one or more completion notices during line editing, it redraws the current directory prompt once and restores any text already typed. If the root exits unexpectedly, surviving programs drain before the boot launcher can return. `kill 1` ends job 1.

### Notification reasons

The [policy service](../kernel/syscall/process_state.c) keeps two bytes for each slot: the latched reasons and the selection of a sleeping WAIT_MASK. Publishing a process clears both. A post sets bits and wakes the target only if it sleeps on one of them. The selected reasons are consumed and written to the saved HL before the process becomes ready, so no kernel call chain waits.

A child's exit posts CHILD to its living parent in the same visit that wakes a child wait. That visit also posts DEATH to every slot. It is the last step of the common exit, so the resources are free by then. KILL alone posts nothing. INPUT comes from the ordinary input list and its recovery deadlines. It is never latched. Device callbacks give no credit to a masked wait, because it has no notification sequence to detect a callback that ran just before arming.

A limit is stored as a 16-bit deadline against the free-running CTC2 count. A limited wait joins the ordinary input list without a route. It keeps the per-tick check active and shortens the next policy visit to at most 255 ticks. Input retries do not move it. Parking turns the deadline into the ticks left, and the end of the exclusive chain turns it back.

### Ending another program

KILL marks a process and every living process below it, and wakes those that sleep. It releases nothing itself. When the [selector](../kernel/syscall/process_state.c) next picks a marked process, it launches it without an entry on its empty permanent stack. The RET goes straight to the return trap, and the ordinary exit releases all resources. This is safe because a suspended application is never inside the nucleus or a driver. Event callbacks stay blocked from that point.

The parent collects the ordinary status 137 (`KOS_STATUS_KILLED`). Each member retires in its own turn, in any order. Orphans of an earlier exit are not below the target and survive. KILL refuses the root, a held process, and any request that touches the active exclusive chain, whose leader must outlive its blocked descendants. A program that hangs with interrupts disabled, an exclusive program or a stuck driver still needs a reset.

When the root itself ends while other processes live, FINISH notes a deadline 781 ticks (5 s) ahead. PUBLISH refuses every new child from then on. The deadline takes part in the input tick like a WAIT limit, so it is found while all processes sleep and also while a single busy one runs. It then marks every process the same way, and the boot launcher continues after the last one. A new root clears the state.

## 6. Crossing into the nucleus

SDCC's C calling convention governs a call between linked functions. The ABI governs a call from any compatible program into a separately built nucleus. An SDK wrapper can change its C implementation while continuing to load the same registers or marshal the same argument record. The distinction also lets an assembly program call the system directly.

There are two crossings. A system operation (BIND, START, WAIT, an XMEM copy, a view preparation) uses `RST 30h` with a selector and, where needed, an argument record in permanent low memory. An operation on a bound object (a file read, a console write, a sound batch) uses `RST 20h`, the channel call, with a register message and no record.

Consider a FILE read whose output buffer lies in an open DATA view. The wrapper loads A with the file's channel handle, B with READ, IX with the buffer address and IY with the buffer word (OUT, 512 bytes), and executes `RST 20h`. The CPU has already pushed the return PC on the process stack when the low stub transfers to the common gate.

The gate saves the caller SP without another push on that stack, switches to its common stack and selects the system bank. It lends no page and writes no DAT entry: the working bank, with the DATA view's entries, stays as it was. The fixed dispatcher compares the handle's row, generation and owner, then captures the buffer as its length, direction and the physical pages behind its first and next logical page, read from the working entries. A pointer into the DATA view is resolved through those entries once; looking it up in the child's home image would put the bytes in the wrong object.

The provider runs under the caller's saved interrupt state and moves bytes with the nucleus copy service, which maps the captured pages into a borrowed window. On return the gate masks IRQs, selects the working bank again and restores the process stack. A safe return boundary also provides an opportunity to deliver a pending event. The application resumes with its previous interrupt-enable state and its view still open. IX and IY survive a channel call. HL carries the provider's signed result and DE and BC two reply words. A structural refusal (a stale handle, an inadmissible buffer, a busy endpoint) sets carry and supplies errno in A before any provider runs. A completed call clears carry and can still return a negative result; a write that reached the provider can have effects before that result arrives.

An `RST 30h` call differs in the middle step: the gate saves the preserved registers, captures the working map and lends the process's low page at system entry zero, so the dispatcher sees the argument record at its original address. BC, DE, IX and IY survive it; AF and HL carry results.

### Operations and result channels

The ordinary entry is `RST 30h`, with A selecting the operation and HL naming its argument block where one is required. The complete block lies in `0100h–1FFFh`; ordinary user buffers lie below common memory, with further range checks depending on the operation. Public records use the packed layouts in [abi/kos](../abi/kos/). Compiler padding must not change those layouts.

| Facility | Selectors | Purpose |
|---|---|---|
| Process | `00h`, `04h–05h`, `0Ch`, `15h–16h` | EXIT, GETINFO, START, REBOOT, executable origin and WAIT. |
| Objects and namespace | `06h`, `08h–0Bh`, `13h` | BIND, UNBIND, enumeration, current-directory and path operations (NS_OP). Calls on a bound handle use `RST 20h`. |
| Events and takeover | `0Dh–0Fh` | NOTIFY, EVENT_RETURN and PERSONALITY. |
| Real-time owner | `10h–12h` | Register, release and inspect the RT route. |
| Extended memory | `20h–26h` | Allocate, free, read, write and inspect objects; publish and acquire a page by name; inspect loader segments. |
| Diagnostics | `28h–2Dh` | Supported memory, I/O and system inspection. |
| Prepared views | `2Eh–2Fh` | Prepare and release descriptors. OPEN, CLOSE, REPLACE, ENTER and LEAVE use the separate `RST 28h` gate. |

An unassigned selector, including `07h`, returns `ENOSYS`. Carry set reports a structural error in A. Carry clear reports completion of dispatch, with HL carrying the primary result. A channel call follows the same carry rule, and its carry-clear HL is the provider's signed result, which may be negative. File transfer counts, EOF and errors must remain distinguishable. An error can occur after some bytes have already reached a device or file.

[errno.h](../abi/kos/errno.h) defines the shared error vocabulary: invalid arguments, absent devices or names, busy resources, capacity exhaustion, unsupported operations, timeouts and I/O failures, plus filesystem-specific conditions. Handle exhaustion uses `EMFILE`; resource or storage exhaustion can use `ENOSPC`. Each operation documents which errors it can return. Internal loader rejection codes and IOC transport status are separate vocabularies and must not be interpreted as carried errno values.

Tools such as the monitor use diagnostic calls to inspect memory and I/O. The nucleus checks the requested range and operation, helping catch mistakes while working on a trusted machine.

## 7. Objects, views and CODE activations

An 8 KiB asset is easy to address when there is a spare logical page. Ten such assets cannot all be permanently visible alongside program code and stack. KonaOS separates **ownership of bytes** from **the address used to reach them now**. A private XMEM object owns a process-accounted list of physical pages. The application holds an opaque handle. Allocation rounds capacity to pages and supplies no initial contents guarantee. A logical zone reserves addresses in which some of those pages can be displayed.

Processes can share one page through [whole-page publication](memory.md#whole-page-publication). A source and its counted alias refer to one page. The manager keeps that page alive across withdrawal and process exit while any acquisition survives. Each caller still controls its own DATA view. Publication has no effect on channel routing.

An EXE may declare up to four disjoint zones in logical pages 1–6. Each has a DATA or CODE use and ordinary primary backing. The address exists even before the first view. Preparing a DATA descriptor records the object range and destination zone. OPEN changes visibility through the `RST 28h` mapping gate. That separation lets a loader do allocation and range checking ahead of a time-sensitive operation.

```mermaid
flowchart TB
    Home["Home<br/>8000h–9FFFh: primary 4<br/>A000h–BFFFh: primary 5<br/>Saved predecessor: none"]
    Home -->|"Prepare views A, B and C"| Prepared["Mapping unchanged<br/>8000h–9FFFh: primary 4<br/>A000h–BFFFh: primary 5<br/>Saved predecessor: none"]
    Prepared -->|"OPEN A"| A["8000h–9FFFh: A[0]<br/>A000h–BFFFh: A[1]<br/>Saved predecessor: home"]
    A -->|"OPEN B"| B["8000h–9FFFh: B[0]<br/>A000h–BFFFh: B[1]<br/>Saved predecessor: A over home"]
    B -->|"REPLACE top with C"| C["8000h–9FFFh: C[0]<br/>A000h–BFFFh: C[1]<br/>Saved predecessor: A over home"]
    C -->|"CLOSE C"| RestoredA["8000h–9FFFh: A[0]<br/>A000h–BFFFh: A[1]<br/>Saved predecessor: home"]
    RestoredA -->|"CLOSE A"| Home
```

REPLACE changes the top without adding a nesting level. A refused replacement preserves the preceding top. A numerical pointer such as `8100h` survives these operations as a number, but names a different byte at each change of backing. A consumer must finish using a pointer before the producer closes or replaces its view. A closed prepared descriptor can be reused while its object remains available. For an offset inside a page, preparation returns a logical address with that same within-page offset and a usable span clipped to the request, zone and object. A streaming reader advances by that span and can prepare the next range without requiring all of the object to fit at once.

Executable segments add a control-flow problem. Suppose a routine in segment A calls a routine in B linked for the same CODE zone. Selecting B inside A and then fetching the next instruction from A would execute B's bytes at the old address. Instead, a permanent SDK veneer enters the prepared CODE descriptor while its own instructions and stack remain visible. ENTER selects B and returns an **activation cookie** identifying this invocation. On the way back, permanent code uses LEAVE with that cookie to restore A before returning into it. Nested calls therefore have distinct cookies even if they refer to the same pinned segment descriptor.

```mermaid
flowchart LR
    Home["CODE zone: home"] -->|"ENTER A through permanent veneer"| A["A active"]
    A -->|"ENTER B through permanent veneer"| B["B active"]
    B -->|"LEAVE B"| ResumeA["Restore A before resuming A"]
    ResumeA -->|"LEAVE A"| Restored["Home restored"]
```

The entry point, process stack, low syscall data, veneers, event handlers and their required code and data stay permanent. Syscalls and IRQs preserve the exact interrupted mapping. An event handler cannot enter CODE or close an interrupted DATA view. Its own scoped DATA views can be unwound on event return. A runtime object with an open referring view refuses free. Freeing an eligible runtime object invalidates its prepared descriptors. Loader segments remain owned until process exit. Handles and cookies have wrapping identities, so a saved stale value cannot be treated as permanently unique.

The native system execution path also distinguishes prepared descriptors
from current activations. Its fixed gates maintain system-bank slots 1–2
through CODE and DATA remaps. The corresponding working-bank slots 9–10
belong to the application image. A working-selected root uses common code
to select system before fetching nucleus code. The system manager and its
metadata may be displaced during ordinary prepared-view execution.
See [native system views](memory.md#native-system-views) for pool membership,
activation bounds, replacement and linked bootstrap inputs.

### Crossing and transfer costs

At 10 MHz, one Z80 T-state is 0.1 microsecond. The following CPU costs were measured with KonaOS 1.0.0. They use the simulator's peripheral peers with maskable interrupts disabled. Raw measurements span the invoking `RST 20h` channel call or `RST 30h` system service through return. SDK measurements include the wrapper through return. Device waits follow the peer model, so these figures describe CPU paths rather than physical card or controller latency.

| Operation and state | T-states | Time at 10 MHz |
|---|---:|---:|
| Unassigned syscall round trip | 1,421 | 142.1 µs |
| Null channel call, provider change / already resident | 2,036 / 1,995 | 203.6 / 199.5 µs |
| SOUND write, 32-byte high-memory buffer | 8,664 | 866.4 µs |
| FILE read, 512 bytes into page zero, provider ring hit | 17,124 | 1.712 ms |
| FILE read, 512 bytes into page zero, provider block-cache hit | 20,587 | 2.059 ms |
| FILE read, 512 bytes into page zero or high memory, uncached stream | 67,052 | 6.705 ms |
| FILE read, 512 bytes into high memory, populating cache miss | 90,423 | 9.042 ms |
| XMEM read / write, 512 bytes in one high logical page, after FILE | 16,800 / 20,086 | 1.680 / 2.009 ms |
| XMEM read / write, 512 bytes across a logical-page boundary, after FILE | 18,467 / 21,753 | 1.847 / 2.175 ms |
| SDK fread, eight 512-byte items, block-cache hit | 186,920 | 18.692 ms |
| SDK fread, eight 512-byte items, populating cache miss | 831,728 | 83.173 ms |

A ring hit uses bytes retained by the reading handle. A block-cache hit avoids controller I/O and delivers bytes to the caller. An uncached aligned block can receive into a captured caller page through an unused provider DATA window in low or high memory. A page crossing or unavailable window invokes the ordinary staged copy. A cache-populating miss also saves the data for subsequent reads. Each operation has its own measured cost.

The SDK splits a file transfer into requests of at most 512 bytes, so that other programs run between them. The two 4 KiB fread rows therefore contain eight FILE requests each. An XMEM read from memory the program owns takes a short path. A write always takes the general path and costs about 0.33 ms more.

Times a user notices, from a key or button until the screen changes, are in [measurements.md](measurements.md).

Prepared views do the descriptor setup once, so opening the view repeatedly only needs the mapping operation. The following transition costs include the calling RST or CALL through its return. Cached veneer overhead subtracts the 27-T direct no-op call. The masked column counts instruction time starting with IFF1 clear; it does not include application work between entry and leave.

| Transition | Total T-states | Masked T-states |
|---|---:|---:|
| DATA OPEN, two pages | 915 | 861 |
| DATA REPLACE, two pages | 1,092 | 1,038 |
| DATA CLOSE to preceding view, two pages | 1,046 | 992 |
| DATA CLOSE to home, two pages | 1,130 | 1,076 |
| CODE ENTER, first activation | 1,142 | 1,088 |
| CODE ENTER, nested over another segment | 1,187 | 1,133 |
| CODE LEAVE to preceding activation | 1,268 | 1,214 |
| CODE LEAVE to home | 1,264 | 1,210 |
| Cached banked veneer overhead | 2,711 | 2,298 |
| Cached ordinary veneer overhead | 3,095 | 2,298 |

Once a DATA view is open, ordinary loads and stores pay no extra per-byte software mapping cost. An application should therefore transfer or process a useful span before closing it. Similarly, batching file, console and sound requests amortizes the fixed service crossing over many bytes or operations. Splitting every byte into its own request repeatedly pays validation, dispatch and map/stack restoration. Buffering saves crossings but adds state, memory demand and delayed error reporting; its benefit depends on the workload.

## 8. Synchronous IPC and the service model

A program that binds a keyboard or a file gets a process-local handle and a protocol type. The path names a **publication**. Its provider has an **endpoint** that understands the protocol and an object identity identifying the instance. The handle lets the nucleus recover those identities, check ownership and route the call. Two programs can use the same integer handle for different objects. Build-time wiring gives drivers resolved endpoint numbers for their dependencies, so a storage provider can call its IOC transport without rediscovering it by path on every read.

Synchronous IPC lets the nucleus lend a bounded buffer and know when to take it back. It also puts one place in charge of map transitions and endpoint reentrancy. Both properties matter even when callers trust each other. A Z80 pointer meaningful inside one map is a poor interface to code running in another.

```mermaid
sequenceDiagram
    participant App as Application
    participant Kernel as Nucleus
    participant Driver as Prepared driver
    participant Copy as Copy service
    App->>App: Load handle, op, DE/HL, buffer and buffer word
    App->>Kernel: RST 20h
    Kernel->>Kernel: Check handle, capture the buffer's pages into request slot 0
    Kernel->>Driver: Enter handler: caller, op, object, DE/HL, buffer word, token
    Driver->>Copy: kos_copy_out(token, offset, source, length)
    Copy->>Copy: Check range and direction, borrow a window per page, copy
    Copy-->>Driver: Bytes moved or -EINVAL
    Driver-->>Kernel: HL result, DE/BC reply words
    Kernel->>Kernel: Retire the request, select the working bank
    Kernel-->>App: Carry clear, HL, DE, BC
    App->>App: Inspect structural result, then the signed result and reply words
```

The register message carries an operation, two argument words and, on return, a signed result and two reply words. A buffer word names one caller span for that invocation, up to 4096 bytes, with its direction. The handler receives the buffer word and a request token rather than the caller's pointer. The copy services (`kos_copy_in`, `kos_copy_out` and the bulk copy from a driver's cache) check the token, offset, length and direction against the capture, borrow one data window per caller page and split copies at page boundaries. The native borrow service (`kos_borrow`) checks the same token, extent and direction. It lends one page through an undeclared DATA window, using the comparing DAT writers that activation uses. A request may replace its own loan. A nested request leaves an outer loan alone, and release restores the displaced page. A driver may use its assigned bulk storage to retain data between operations. Mapping a driver's low bulk region lends that mapping for a limited span; such access must end before a conflicting remap. Returning from dispatch retires the token. A later request can reuse the same slot and token value. Discard it at return.

For example, let a viewer request 32 bytes into a DATA view at 9FF0h. The first sixteen destination bytes use the physical page currently at 8000h–9FFFh. The next sixteen start at offset zero of the page currently at A000h. Under the driver map, 9FF0h can be driver storage. Capturing the caller's two entries before dispatch lets the copy service reach the right destinations even when those physical pages are far apart. The driver receives a token and a length. It never has to reconstruct the viewer's address space.

A driver-to-driver call (`kos_ipc_call`) takes the next request slot and preserves the outer call's state; it can forward a sub-range of its own buffer by setting the buffer word's forward bit. Dispatch allows at most four levels and refuses recursion into an active endpoint unless it declares reentrancy. A persistent driver with shared scratch must honor that declaration. A synchronous return tells the caller when the endpoint finished using its buffer. The provider's signed result tells it whether the operation succeeded and, for a transfer, how much progress it made.

## 9. Names, objects and files

The root router recognizes a small, static set of providers. The root exposes the top-level namespace. Under `/system` the nucleus presents flat, immutable recovery entries. Under `/fs` the external filesystem provider manages files and directories. Under `/dev` driver publications expose typed objects. The nucleus normalizes separators and dot components and resolves relative paths against a process's current directory. A child receives a copy of that directory, so changing it in the child leaves the shell's location intact.

Bind resolves a path, obtains any provider-side object, and assigns a channel handle: a channel-table row and its generation, owned by the binding process. A channel call uses that handle and its protocol. UNBIND frees the row and invokes provider cleanup where required; the row's next binding takes a new generation, so a stale copy of the handle is refused. A program's standard output and input channels are the handles the loader writes at 00FEh and 00FFh of its startup block, or 0 when the parent established none. A FILE object carries an open cursor. FS operations work on the namespace, for example looking up metadata, enumerating directories or changing names. Holding a file handle and enumerating its parent directory consume different state.

```mermaid
flowchart TB
    Read["fread"] --> Buffer["SDK stream buffer"]
    Buffer --> Raw["Raw FILE read"]
    Raw --> Lookup["Channel admission and buffer capture"]
    Lookup --> File["IOC-FAT file and cursor"]
    File --> Cache{"Cache hit?"}
    Cache -->|"Yes"| Copy["Descriptor copy to caller"]
    Cache -->|"No"| IOC["IOC command and bulk transfer"]
    IOC --> Loan{"Eligible DATA loan?"}
    Loan -->|"Yes"| Direct["Receive through caller-page loan"]
    Loan -->|"No"| Copy
    Direct --> Items["Stream supplies requested items"]
    Copy --> Items
```

On a buffered read, the application first consumes locally available bytes. A refill issues a bounded request. IOC-FAT can satisfy it from a cached block or request data from the controller. The returned count determines how far the provider cursor advances. The SDK may have read ahead, so the stream's logical position tracks bytes consumed by the application. For a recovery file, routing reaches a nucleus FILE cursor over a validated ROMFS extent. Fixed copy windows make its physical ROM pages readable in chunks. The same stream interface works before writable storage is available.

SDK FILE reads and writes accept up to 4096 bytes and issue requests of at most 512 bytes. Buffered streams and explicit loops arrange larger transfers. Direct channel calls retain a single request. Directory iteration retains its own cursor or cookie. Short counts, EOF and negative results have distinct meanings. A buffered write can succeed locally and fail later on flush. In particular, if a prefix reached storage before a failed push, retrying the retained dirty buffer can repeat that prefix. Local close can discard the slot even when release fails. Software that needs to report save failures must check the operation at which buffered bytes actually leave the process.

## 10. Interrupts, events and real-time NMI

A device can require attention while a child is running, while a zone is open or while the nucleus is servicing a request. KonaOS uses three execution paths with different entry conditions and budgets.

**A maskable IRQ services hardware.** In IM2 the device-supplied vector selects an entry through a table in common memory. The interrupt source is claimed by a driver so dispatch can find a handler and its prepared mapping. An unexpected interrupt or an unclaimed source contributes diagnostic state for the monitor. The transition path preserves the interrupted registers, including alternate state, stack and mapping. The executive uses the fixed ISR stack, forces the owning handler's prepared mapping and invokes its installed handler. Drivers can acknowledge hardware and post a notification. They cannot borrow foreground copy scratch during this interruption. Dispatch is non-nested. It restores displaced pages, registers and SP and ends the ordinary enabled path with adjacent EI/RETI. If the interrupted program was displaying object B, it returns to B even if its primary page for that address belongs to a different allocation.

**An event delivers work to a process.** Ordinary IRQ return skips selection when the common pending-event hint is clear. A positive hint requests a masked scan and can outlive the final credit. The application subscribes on a handle and supplies a permanent handler through the SDK trampoline. A driver may post multiple occurrences while delivery is deferred. Pending/missed state coalesces occurrences and counters can saturate. At an eligible foreground boundary, the nucleus retains an event frame on the permanent process stack and enters the trampoline. The SDK preserves its designated low marshaling state while the handler runs. EVENT_RETURN unwinds handler-scoped views and resumes the interrupted computation or delivers pending work. The frame itself occupies 22 bytes before handler stack growth. The handler and everything it calls must stay mapped, and it must take care with library scratch storage shared with the interrupted code. Event delivery supplies neither an independent thread nor an exact sample clock.

**An NMI meets a real-time device deadline.** The IOC clock can interrupt even inside DI, including between the mirror store and the DAT OUT. Hardware pushes the interrupted PC on the current stack and enters at `0066h`. The low stub forwards into common memory. The registered owner needs common-resident instructions and state, a bounded stack footprint, register preservation and RETN. Changing DAT entries here could invalidate a foreground map transition half-way through. Registration checks the handler address; the handler author is responsible for its instructions and stack use.

For PCM audio the foreground reads compressed data, decodes it and publishes only completed sample pages in common SRAM. The installed NMI routine saves AF, outputs one sample to the DAC and advances its pointer. At the producer boundary it can replay the finished page. It restores AF and returns directly. File reads, decoding and page allocation would all make the sample interval depend on foreground latency. Buffer capacity gives the producer time to refill, but the actual margin depends on clock rate and refill cost. Releasing the RT vector and stopping the clock are separate responsibilities.

### One interruption, two address spaces

Consider a foreground service operation that has entered the nucleus and is using a system window to access an application buffer. At that instant an enabled maskable interrupt arrives from a device whose handler needs its own prepared mapping. The window contents at the interruption are not necessarily the nucleus's loader home pages, nor are they necessarily those of the driver that owns the IRQ.

```mermaid
flowchart TB
    Foreground["Foreground operation<br/>System map S; SP holds foreground continuation"]
    Foreground -->|"IRQ"| Common["Common transition<br/>Retain interrupted state"]
    Common --> Handler["ISR stack and prepared handler map<br/>Acknowledge device; optionally post event"]
    Handler --> Restore["Restore S, interrupted SP and registers"]
    Restore -->|"RETI"| Resume["Foreground operation continues"]
```

The handler cannot treat the windows that it displaced as scratch that belongs to it. Nor can it assume that it interrupted an application directly. The exact system context is part of the interrupted operation. Restoring that context lets the foreground code finish its copy, return through its own gate and eventually restore the application's working map.

Each six-byte common subscription row holds the encoded owner (slot plus one, zero for free), handle and saturating pending and missed counts. A matching active process can receive a delivery. Delivery reads its trampoline and handler from the corresponding private binding in the process page. The active handler flag, frame pointer and return context travel with each suspended owner. An interrupted handler resumes with its original mapping and cannot nest another delivery before EVENT_RETURN.

If the interrupt posted an event, the event and the IRQ have different continuations. Hardware service is complete when the IRQ path returns. Application work can be delivered only at an appropriate foreground boundary and consumes space on the application's permanent stack, not the ISR stack. Multiple notifications can accumulate before then. The application should interpret the delivered count as pending work rather than as a series of precisely timed calls.

The real-time route solves a different problem. An audio sample may be due even while the foreground is updating a DAT entry or while maskable interrupts are disabled. It cannot wait for the event mechanism. Its NMI handler must be able to run with the interrupted mapping intact. The fixed/common residency constraints thus become stricter as the timing requirement becomes more immediate.

| Execution path | Work appropriate to the path | Work to keep out of the path |
|---|---|---|
| Driver IRQ | Device acknowledgment, short resident hardware service, posting notifications | Foreground copy scratch and general application work |
| Application event | Short foreground callbacks whose code and data stay mapped | Assumptions of independent execution or exact sample timing |
| RT NMI | Common-resident, bounded device output | Mapping changes, file loading, allocation and unbounded decoding |

The boundaries matter when choosing where to place a playback routine, an event callback or a driver helper. See [memory](memory.md) for the residency rules, [ABI](abi.md) for entry and return conventions and [audio](snd-sdk.md) for the producer/consumer example.

## 11. Resident drivers and hardware ownership

A driver MOD contains linked entry bindings, endpoints, dependencies and publications. Reset installs CODE and canonical object backing. The loader publishes endpoints and invokes boot entries and initialization in their prepared mappings. Initialization receives callbacks and resolved dependencies. A driver that keeps dependency information copies it out of the reused bootstrap array. Normal operation retains driver code and device state for the life of the system. Releasing an application handle gives the driver an opportunity to restore hardware policy. It does not unload the module.

| Service | What happens behind the interface |
|---|---|
| SIO | Provides serial I/O and exclusive direct-port ownership. Polled early serial supplies diagnostics before the full console exists. An application that owns the serial device can run a timing-sensitive port loop. |
| IOC | Owns the controller link, its command/reply lane and bulk data lane. The driver waits for command readiness. A matching READY lets the driver transfer the requested chunk. Completion is checked against the expected operation, including DONE where required. Recovery clears stale transfer state before a new command uses the link. |
| HID and JOY | HID interprets IOC keyboard and mouse reports for typed input clients. JOY samples controller ports and publishes separate controller objects. The console can consume keyboard input while a graphical application can use the device interfaces directly. |
| V9958 and foreground presentation | VIDEO controls display access, reset, interrupt release and display generation. The SDK combines keyboard, display and serial channels. A healthy foreground handoff preserves pixels. Destructive graphics use requires fresh presentation. |
| TIMER | A CTC-backed service exposes counters, rates and event subscriptions. Several elapsed ticks can accumulate before foreground code receives an event. |
| SOUND | Afternoon Blend provides PSG and DAC output. SOUND reports capabilities and direct information, accepts batches and handles release/reset. The application chooses an appropriate output path under exclusive ownership. |
| IOC-FAT | Uses IOC transport for external storage, retains provider-side FILE/DIR state and caches blocks and paths. It supplies the operations exposed by the namespace at `/fs`. |

Exclusive VIDEO, SOUND or SERIAL binding lets a client obtain the information required to issue port operations itself. Doing each pixel, PSG write or serial byte as a separate service crossing would spend time changing maps and stacks at the point where latency matters most. The driver still decides who may acquire the device and how to restore shared use. Clients must finish queued work, respect reported capabilities and release ownership. As elsewhere in KonaOS, this relies on programs cooperating.

### Driver images, bootstrap and composition

A MOD file carries a `KDRV` binding record for a driver linked into the selected image. Its header identifies the linked boot and init entries, their prepared CODE and DATA views, and any bulk backing. The endpoint, dependency and publication tables bind dispatch entries, resolved peer numbers and named objects to the same checked link. Reset installs the linked bytes and reserves their backing pages. The [driver binding reference](module-format.md) defines the records and their link-generation digest.

The host resolves the selected driver set before boot. Required dependencies must resolve in the configured order; an optional unresolved dependency is represented by zero. The target installs the resulting records and backing, rather than relocating arbitrary modules or discovering hardware. A provider's dependency number, its published object identity and a client's handle serve different purposes and are not interchangeable.

Driver boot runs with its prepared mapping, IRQs masked and the common boot stack available. Initialization receives a bootstrap bundle containing the nucleus callback table and resolved dependencies. The callback table remains nucleus-owned; retained dependency numbers must be copied because the loader reuses the dependency array. Persistent state belongs in the driver's resident storage, and runtime code must not depend on boot-only visibility.

The [bootstrap API](../drivers/include/driver.h) supplies peer calls, descriptor copies, bulk access, early-console access, IRQ claims and event support. It is a function-pointer table with a fixed field order and no version field, so drivers and nucleus need matching definitions. Drivers import this interface rather than nucleus-private symbols. Check each callback before using it from an IRQ or while a page-zero span is open: some need mappings or scratch space that are unavailable there.

Composition follows service dependencies. HID and IOC-FAT use IOC transport. Applications combine INPUT, VIDEO and SERIAL through the SDK. A provider can implement several endpoints or publications without creating separate schedulable tasks. Initialization may claim hardware or publish state before a later step fails. If a required driver fails, boot stops. Drivers initialized earlier stay in place, and their hardware settings are not automatically undone.

## 12. Programming with the SDK

An application is an ordinary EXE. Windows on the desktop, the clipboard and settings are calls of `libkos`. Its startup code sets up the runtime, interprets the argument tail and calls main. Returning from main follows the SDK exit path. The program rule selects startup, libraries and placement for SDCC. Use zero-initialized writable globals and initialize them at runtime. Constants, permanent state and declared segments have distinct placement requirements.

| Library | Work it does for an application |
|---|---|
| `libkos` | Marshals register ABI calls and provides process, object, memory, file, input, event and device operations. Segment helpers and generated veneers coordinate temporary visibility. |
| `klibc` | Supplies compact C facilities including strings, formatting and buffered byte streams. Its small fixed FILE pool matters even when the process has handles left. |
| `libgfx` | Acquires VIDEO, negotiates direct access and draws through V9958 ports. Applications own mode selection, presentation, upload lifetime and the layout of their VRAM resources. |
| `libsnd` | Acquires SOUND and renders manual PSG voices, ZTR tracker songs or pre-rendered ZVG commands. Foreground service supplies data, resident ticks advance playback, and the PCM path uses common-memory NMI output. |
| `libtui` and widgets | Maintain a logical surface of character/attribute cells, clip windows, decode input and flush changed cells to the console. Optional controls add interaction and layout above this surface. |
| `libcon` | Shows text on the local screen or a serial line and hands the screen to child programs. |
| `libui` | Draws bars, menus and dialogs and follows the mouse for a program that has the whole screen. |
| `libapp` | Opens the resources of the program's own APP and resolves an APP for its start. |
| `libkres` | Looks up named resources inside an ordinary file, supplies readers and stages data into memory objects. A container remains the owner of access needed by borrowed descriptors. |

A reader packages read, seek and size operations with a context. A loader can consume memory, a file stream or a KRES entry through this interface. Copying the reader copies access to its backing state, including any shared cursor. Keep the context alive until the last player or loader releases it. Close dependent consumers before releasing the handle, view, object or exclusive device they require.

Optional libraries are static archives. Selecting a library allows the linker to pull members needed by the program and their dependencies. A callback stored in a table may need explicit placement metadata so its code stays reachable during an event or a segment switch. Size alone is a poor guide: a small helper can require permanent placement because of who calls it. Check operation-specific errors, short counts and flush or submission results while the caller still has the state needed to respond.

### Executable layout and process startup

An EXE carries a `KEX2` header, primary payload and CODE/DATA segment records. The header declares format, ABI and board compatibility, image and BSS sizes, entry offset, permanent stack and up to four zones. Segment records carry identities, kinds, link addresses and payload extents. The file contains linked bytes, not a runtime relocation program. The [EXE reference](exe-format.md) supplies the record layout and rejection rules.

The loader places the primary image at `0100h`, builds the low vectors and startup block, zeros declared BSS and supplies a permanent stack. Entry is `0100h + entry_offset`; HL identifies the startup block at `0080h`. The raw argument tail is at most 123 bytes. The SDK copies it into permanent storage before its first syscall, initializes CODE descriptor caches, splits arguments into its bounded argv array and calls main. Returning from main takes the SDK exit path; returning directly from the process entry is a fault. The loader sets up entry state; the startup adapter turns that into the call to main expected by the compiler.

### Programs supplied in the recovery store

Store contents are selected by [the production system file](../systems/production.json). These programs use the same executable format and service interfaces as programs loaded from external storage.

| Program | Role |
|---|---|
| `kview.exe` | Local desktop and application launcher. |
| `shell.exe` | Local recovery and serial root shell. Resolves commands, invokes child programs and reports their status. |
| `monitor.exe` | Recovery console, memory/I/O inspection and explicit program launch. |
| `files.exe` | File browser of the desktop. |
| `settings.exe` | Which program opens which kind of document. |
| `logo.g6` | The logo in **About KView**, a picture of 56 by 46 pixels. |

The hardware exercisers are not in the local image. The validation and serial images carry them, and they run from a card: `hwtest.exe` (its full diagnostics require the validation image), `timer.exe` (stopwatch, timed file transfer), `beat.exe` (device events with audible timing, serial image only), `mouse.exe` and `joy.exe`. `make all` builds them in `build/sys/user`.

The [validation system](../systems/validation.json) starts the shell and replaces KView with the extended-memory fixtures `xmem_selftest.exe`, `xmem_child.exe`, `xmem_far.exe` and the filesystem fixtures `fs_selftest.exe`, `fs_child.exe`. The [shipping serial system](../systems/serial.json) omits KView and these fixtures.

Being present in ROMFS does not make a program part of the nucleus. The launcher chooses the boot program and fallback policy; each program otherwise owns its own pages and process-local resources. The store is a recovery and distribution mechanism, not a separate application ABI.

## 13. Graphics, music and resource pipelines

```mermaid
flowchart LR
    Art["Artwork"] --> Tools["KIMG tools"]
    Tools --> Storage["File / KRES / XMEM"]
    Storage --> Gfx["libgfx"]
    Gfx --> VRAM["V9958 VRAM"]
```

The host converts artwork to a mode-specific pixel representation and optional palette. KIMG records mode, geometry and payload length so the consumer can plan the upload. YJK encodes luminance with chroma shared across a pixel group. YAE also permits palette-selected pixels. Encoding these choices on the host allows the target to stream display-ready bytes. Drawing operations that assume individually indexed pixels must respect the selected mode.

The viewer acquires VIDEO, sets the mode, chooses a destination screen page and reads bounded chunks. For XMEM it opens the appropriate view only while using each mapped chunk. VRAM has its own address and command state. The upload owns that state until it ends. Glyph atlases, sprite tables and screen pages must occupy compatible regions. To present a completed back page the application submits pending batches, waits for the relevant hardware completion and selects the display page, synchronizing with vertical blank where required. Submitting, completing and displaying are three different operations.

```mermaid
flowchart TB
    Score["CSM score"] --> Parse["Parser and semantic analysis"]
    Parse --> Timeline["Musical timeline"]
    Timeline --> Allocation["Voice allocation"]
    Allocation --> Backend["SN76489 backend"]
    Backend --> ZTR["ZTR file"]
    ZTR --> Playback["libsnd playback"]
    Playback --> Sound["Afternoon Blend"]
```

A CSM author writes roles, patterns and sections in musical time. Instruments describe how notes sound. Orchestras, layers, scenes and forms specify how material combines over the piece. Targets and routes connect these musical roles to realizations the backend can play. The compiler resolves timing and simultaneous demands, assigns finite hardware voices and lowers the result to ZTR orders, instruments and sparse channel patterns. A score can express intent before choosing a hardware realization. Allocation and backend diagnostics expose where that realization runs out of voices or cannot express the request.

ZTR is the handoff between composition and playback. The player needs no CSM parser or allocator. Foreground code loads resident tables and prefetches order data. Resident tick code interprets events, effects and instrument macros, updates PSG tone/noise and attenuation, and emits changes. ZVG moves more work to the host: its player consumes prepared register commands and waits from a refillable ring. Keep only one ZTR or ZVG stream tick-active. Streaming cuts primary-memory demand but introduces a producer deadline. A KRES entry can supply either pipeline through a reader while the container stays open. It adds names and packaging to a file without adding a new filesystem provider.

## 14. From source to a bootable system

```mermaid
flowchart TB
    Sources["Application sources and static libraries"] --> Objects["SDCC objects"]
    Objects --> Placement["Placement and veneers"]
    Placement --> Link["Link"]
    Link --> EXE["EXE"]
    DriverInputs["Driver sources, manifests and system selection"] --> Dependencies["Dependencies and placement"]
    Dependencies --> MOD["Linked MODs"]
    EXE -->|"Configured programs"| ROMFS["ROMFS"]
    MOD -->|"Selected modules"| ROMFS
    Resources["Resources and drivers.man"] --> ROMFS
    Nucleus["Reset, nucleus and common objects"] --> Checks["Checked kernel placement"]
    ROMFS --> Checks
    Checks --> ROM["ROM image"]
    SDKInputs["SDK headers, archives, host tools and build rules"] --> SDK["Standalone development kit"]
```

The assembler and compiler produce relocatable objects. Archive selection determines which library members participate. For applications the host examines references, assigns permanent and segmented code and data, and generates veneers for crossings. Link results determine entry, stack, zone geometry, payload and zero-fill sizes. Packing turns these into an EXE that the target loader can check and copy without solving placement again. Indirect callbacks matter because ordinary direct-call analysis can miss a dependency that must remain permanent.

For the system, configuration selects standard channel routes, drivers, dependencies and the boot program. Kernel placement binds the selected drivers’ CODE and DATA, resolves endpoint numbers and dependencies, and checks the linked ownership. ROMFS contains the derived driver records, manifest and selected files. Final packing places reset, linked nucleus regions and the recovery store into the 512 KiB ROM. Kernel object declarations select the link windows. The placement checker checks exact linked operands, DATA visibility, gate transitions and remap writers. ROM packing depends on the checked result. The native profile exercises the shared runtime and manager bindings. The production profile requires the complete verified binding graph before it admits image packing.

Standalone SDK packaging gathers matching headers, libraries, tools and rules so another project can reproduce the application build against the same interfaces. The packager traverses files in a stable order and normalizes archive metadata, including timestamps and ownership, so host directory order and account names do not change the release archive. Debugging uses the ROM, executable and matching map. Record the selected DAT context and physical page with a logical breakpoint, since several routines can execute at one address. A simulator can exercise mapping and failure paths. MAME with the matching machine and debugging plugin can run complete programs and inspect device traffic. Physical interrupt timing, wiring, controller behavior and analog sound require observations on the board.

### Why placement matters to both host and target

The output of a build is not merely a sequence of Z80 instructions. It is a description of instructions that expect to find particular other instructions and data at particular logical addresses. For permanent code the expectation is straightforward. For application CODE segments and prepared nucleus and driver views the expectation is conditional: each entry requires its declared backing before execution.

A linker gives each symbol an address, but a mapping change can put different bytes at that address. KonaOS's placement tools check this extra wrinkle. A veneer has to stay available while it replaces the region containing its caller. An interrupt callback needs all of its code and data to stay reachable, including anything it calls. When a placement check fails, the problem may be what stays mapped, even if there are plenty of free bytes.

The packers then record the results in forms the target can consume. The loader checks that an image fits, allocates its backing pages and loads it. Dependency resolution and linking are already done on the host. This is why the binary formats are worth reading as part of the system architecture: they are the handoff between a relatively capable host and a resource-constrained runtime.

For the practical commands and tools, start with [development](development.md). The [EXE](exe-format.md), [MOD](module-format.md) and [ROMFS](romfs-format.md) references describe the resulting artifacts from the perspective of their producers and consumers.

### System selection and build checks

`systems/<name>.json` describes one image; `make SYSTEM=<name>` selects it. The production selection combines the serial, controller, input, video, timer, sound, joystick and filesystem drivers with KView, the shell and recovery programs.

| System field | Meaning |
|---|---|
| `schema`, `name` | `kos-system-1` schema and image identity. |
| `drivers` | Ordered driver manifest identifiers; dependencies must resolve against the selected composition. |
| `boot` | EXE path under `/system` to launch. |
| `after_exit` | `desktop` selects recovery shell after KView, `relaunch` repeats the selected program and `monitor` selects the monitor after a run. |
| `store` | Additional recovery-store files, including the selected boot and fallback programs where required. |
| `cflags` | Additional image compilation flags. |

System generation emits make inputs, the store manifest and `drivers.man`. The checked link resolves endpoint dependencies and driver entry symbols against the selected declarations. Store order places selected MOD images first, followed by `drivers.man` and the requested files. This order and the endpoint/dependency plan must agree with the target loader.

| Host component | What it does |
|---|---|
| [systemgen.py](../tools/systemgen.py) | Check image configuration, dependencies, publications and boot policy; generate coordinated build/store inputs. |
| [exeplace.py](../tools/exeplace.py), [exemanifest.py](../tools/exemanifest.py) | Plan application residency and veneers; derive executable metadata from linked placement. |
| [exepack.py](../tools/exepack.py) | Validate primary/segment/zone geometry and serialize the EXE. |
| [modpack.py](../tools/modpack.py) | Serialize and validate checked driver metadata. |
| [romfspack.py](../tools/romfspack.py) | Pack the recovery directory and payload extents. |
| [kernelplace.py](../tools/kernelplace.py) | Compile and link from the kernel placement declaration, verify linked windows and crossings, and derive prepared provider records. |
| [pack_image.py](../tools/pack_image.py) | Validate linked image geometry and entry/vector constraints; assemble ROM and emit common-memory accounting. |

`make check` compares the image hash before and after a clean rebuild, then runs `check-fast`. The latter builds required fixtures and the SDK, runs host and simulator discovery, and repeats map and image checks. The hash comparison catches unexpected differences between builds. Simulator tests exercise the software; timing and device behaviour also need testing on the board.

The standalone SDK uses the same `mk/kos.mk` application rules as the tree. It carries matching public headers, startup, archives, tools, template and examples. Application authors can therefore build without the nucleus sources while retaining the same placement rules and executable format.

### Checking the main mechanisms

The tests follow transitions step by step as well as checking the result. The [system acceptance tests](../tests/test_system_acceptance.py) cover the following behaviour, with additional tests for views, CODE zones, IRQs and NMIs.

| Mechanism | What the tests check |
|---|---|
| Reset independence | Arbitrary DAT power-on entries cannot affect pass-mode boot. |
| Translation | All sixteen entries select the intended 8 KiB region and preserve its offset. |
| Context selection | Selecting a prepared context changes the whole map without rewriting its entries. |
| Common reachability | Transition code, required data and stacks remain reachable across each context switch. |
| Port decoding | Entry writes honour the upper I/O address; a control write does not alter a DAT entry. |
| Physical storage | ROM remains read-only, SRAM is writable and bootstrap copies bytes explicitly. |
| Service crossings | Syscall and IPC returns restore caller buffers, mapping and SP, including open views and CODE activations. |
| Interruptions | IRQ, NMI and nested service paths restore the exact interrupted continuation. |
| Process and view lifetime | EXEC/exit, allocation, descriptor invalidation and zone restoration preserve ownership and reclaim partial children. |
| Reboot | A successful controller reset reaches the deterministic pass-mode ROM boot view. |

Instruction-boundary injection is especially important for mirror-before-OUT windows and stack changes. A final map comparison alone cannot detect an instruction fetched through the wrong intermediate map. The simulator helps test these awkward cases repeatedly. Testing on the board checks the wiring, interrupt acknowledgement and real device timing.

## 15. Personality takeover

An execution personality supplies the CPU environment, memory layout, entry conventions and hardware assumptions of another kind of program. The implemented transition is a whole-machine handoff. The foreground program first builds its destination image in owned XMEM pages, including anything the destination needs for stack, entry and interrupts. It submits eight object-page records and an entry address to `SYS_PERSONALITY`.

While services still work, the nucleus checks the request, resolves every record to owned SRAM and copies the page list into stable storage. If a check fails, the call returns an error. Otherwise the nucleus masks IRQs, redirects RT to idle, attempts IOC RT release and sound shutdown, stops the CTC channels and enters the fixed switch. The switch installs the destination map and transfers control. The switch uses bytes immediately below the entry address for its transition stack, so the destination image must leave room for them.

At that point there is no retained continuation. Process records, open objects and driver state have been abandoned. Device shutdown attempts need not have been acknowledged. The destination assumes responsibility for its vectors, stack and hardware. Takeover supplies no returning CP/M environment or filesystem bridge. Ordinary synchronous EXE execution restores a parent; whole-machine takeover does not.

## 16. Recovery, diagnostics and limits

Start diagnosis by asking which services could already have run. A failure before common SRAM and the stack are ready cannot use a C diagnostic routine. Early polled serial has bounded waits and can drop characters. ROMFS rejection occurs before normal drivers and the shell. Required module initialization can fail after allocations or publications have become visible. Boot stops there because later services could otherwise run with missing dependencies.

After the launcher becomes available, the recovery monitor is an ordinary program. It accepts console commands, can poll a serial command lane, inspect supported memory and I/O ranges, and exercise synchronous execution. The nucleus still checks its diagnostic requests. A functioning monitor distinguishes failures in an application or external storage from failures that prevent any program from running.

Resource limits are independent. A free physical page does not imply a free process slot, handle, descriptor, activation, FILE slot or device lease. The packed common code/data ceiling is 3072 bytes. Driver hot storage, boot/bulk storage, transition stacks and the RT region have separate budgets. The build reports how much space each region uses. Stack sizes need checking against the actual call paths, including NMI interruptions. Event subscriptions encode each owner as its slot plus one. Zero marks a free subscription.

When adding something, follow what happens on an error too. A failed load can clean up a partially built child, but a failed write cannot take back bytes already sent to a file or display. Releasing a handle does not necessarily mean the hardware has finished resetting. For mapping changes, keep track of the code, data and stack needed at each step. For temporary descriptors and callbacks, be clear about who uses them and when they stop being valid.

### Memory use and available space

The logical layout imposes separate capacities. Fixed nucleus code/data must fit below the driver and ISR stacks. Prepared CODE groups occupy their own backing and can execute at overlapping logical addresses. Driver CODE groups have their own physical pages. Primary and secondary DATA objects preserve state across CODE changes. The [residency configuration](../config/residency.json) and [memory constants](../platform/zephyr80/private/memory.h) define these regions.

| Region | Logical addresses | Capacity |
|---|---|---:|
| Fixed nucleus, excluding reserved stacks | `2000h–5CFFh` | 15,616 |
| Prepared CODE group | `6000h–9FFFh` | 16,384 per group |
| Driver hot, including I/O state | `6000h–DFFFh` | 32,768 |
| Driver boot/bulk | `0000h–5FFFh` | 24,576 |
| Driver mapped, within boot/bulk | `0100h–1FFFh` | 7,936 |
| Packed common code/data/constants | `E000h–EBFFh` | 3,072 |

The mapped driver row shares the boot/bulk budget. The packed common ceiling is separate from RT buffers, vectors and transition state elsewhere in the common page.

| Stack reservation | Size | Placement constraint |
|---|---:|---|
| Driver call stack | 512 bytes | Fixed `5D00h–5EFFh`. |
| ISR stack | 256 bytes | Fixed `5F00h–5FFFh`. |
| Syscall gate stack | 384 bytes | Included in packed common storage. |
| View transition stack | 8 bytes | Common; accommodates the bounded mapping transition. |
| IRQ transition stack | 128 bytes | Common `FE08h–FE87h`. |
| Boot/runtime stack | 376 bytes | Common `FE88h–FFFFh`, initial SP `0000h`. |

The placement tools check stack locations and which mappings leave them visible. Call depth and an NMI arriving during a call also matter when sizing a stack. If fixed or common space fills up, look for code that can move to a prepared CODE group or run only at boot. A cross-window entry needs a checked gate and stable data. A boot-only section is reachable only during its declared boot context. Moving bytes is useful only if the code can still run when needed.

## 17. Protection and system boundaries

KonaOS assumes that its programs and drivers cooperate. The DAT supplies address translation without privilege levels, access attributes or memory protection. code can issue I/O instructions, modify mapper state or corrupt another component. Handles let the nucleus check ownership without exposing provider addresses, but they cannot stop a program from writing directly to memory or I/O ports.

Checks are still worthwhile on a hobby machine. They catch bad sizes and addresses, keep metadata usable across remaps and make bugs easier to track down. The nucleus checks service requests, and loaders, drivers and host tools check their own inputs. Code that writes directly to memory or hardware still needs care.

| Area | What KonaOS provides |
|---|---|
| Foreground execution | Timer-preemptible applications, serialized kernel calls, explicit exclusive execution and synchronous SDK calls built on START and WAIT. |
| Service calls | Synchronous, bounded-depth IPC. Events defer notifications; they do not create queued asynchronous RPC or independent threads. |
| Driver lifecycle | Drivers are selected and linked into a system image and remain resident. There is no general hot unload, restart or revocation mechanism. |
| Memory | Explicit page ownership and prepared views; no demand paging, swap or protection domain. Each process accounts for its own objects. A published object can be opened by name and written by all that hold it, without a lock. |
| Executable loading | Prelinked primary images and declared CODE/DATA segments; no general dynamic linker or runtime relocation service. |
| Namespace | Static providers and build-time device publications. No general runtime mount, hardware discovery or device registration service. |
| Filesystem abstraction | Paths, typed handles and provider operations; the model supplies no Unix permission/security model, symbolic-link layer or pipe abstraction. |
| Personalities | Whole-machine takeover is one-way. A returning compatibility environment and its filesystem translation are outside the execution model. |
| Real-time output | A bounded common-resident NMI routine serves device deadlines. Foreground events and file operations supply no universal latency guarantee. |

## 18. Portability and compiler integration

The platform directory describes the machine. Executable mechanisms remain in boot, nucleus and drivers, even when their implementation depends on the Z80 or the mapper. Portability means identifying those dependencies explicitly, rather than assuming that changing port constants alone produces a new target.

| Machine-dependent implementation | concept it supports |
|---|---|
| Reset path, ROM layout, DAT entries and common-page geometry | Boot loading, process address spaces and safe transitions. |
| Z80 RST/register ABI, IM2/NMI entry and stack machinery | Service entry, deferred events and real-time ownership. |
| Prepared CODE and driver DATA mapping | Resident implementation with explicit reachability and lifetime. |
| SIO, CTC, IOC, video and sound register behaviour | Typed protocols, namespace providers and negotiated device ownership. |
| Linker areas, placement analysis and veneer instruction sequences | Permanent code, declared segments and restored caller continuations. |

Process ownership, handles, endpoints, protocols, descriptors and namespace routing do not depend on a particular peripheral register address. The ABI and EXE geometry do depend on page size, address width and calling conventions. A port needs implementations of those interfaces and an executable format suited to its layout. The EXE board/ABI fields let the loader reject incompatible programs. Direct-access graphics and sound backends also require platform implementations even when their higher-level SDK calls retain the same meaning.

### Using another toolchain

The operating system consumes records and linked bytes, not SDCC source syntax. Supporting another compiler nevertheless requires coordinated startup, register adapters, placement and packaging. It is not sufficient to replace the compiler command.

| Integration component | Work needed |
|---|---|
| Startup and runtime | Accept entry/SP/startup state, initialize supported C runtime state, marshal main arguments and terminate through EXIT. |
| Syscall and event glue | Marshal packed argument records and registers, translate both result channels, and preserve permanent event code/data and stack. |
| Segment calls | Execute the crossing in permanent code, ENTER the prepared CODE descriptor, retain its activation cookie and LEAVE before returning into displaced caller code. Preserve the compiler's argument, return-value and register conventions. |
| Placement analysis | Identify direct references, indirect callbacks, code and data that must stay mapped and named segments; place entry, stack and transition helpers outside replaceable zones. |
| Link-output adapter | Supply reliable symbol/area addresses, initialized bytes, BSS extents and segment geometry to executable-manifest generation and packing. |
| Validation | Check linked reachability, executable records, nested cross-segment calls, error paths and interruption during transitions. |

The SDK's [ordinary veneers](../user/sdk/src/vcall.asm) and [banked-call adapter](../user/sdk/src/bcall.asm) implement these pieces for SDCC. Their register and stack details are compiler-specific. Another toolchain can implement the same view operations, but cannot assume an identical trampoline or derive placement solely from function size. The host tools' SDCC map/object readers likewise require adapters for another link format.

## 19. Glossary and reading map

| Term | Meaning |
|---|---|
| DAT context / working image | A hardware set of eight translation entries / the page list used to populate the working context. |
| Common / fixed / movable | Common is visible in both contexts. Fixed nucleus pages stay visible in system context. Prepared CODE groups share a system execution window in turn. |
| Prepared driver binding | Linked CODE entry and its required canonical DATA apertures. |
| Primary page / zone | Ordinary process backing / a declared logical range where alternate backing may appear. |
| Object / view / activation | An owned list of physical pages / a prepared mapping onto a zone / one entered CODE invocation with a restoration cookie. |
| Publication / endpoint / protocol | A provider's named offering / its dispatch destination / the operations and results understood there. |
| Handle / IPC descriptor | A process-local binding / a bounded, direction-checked buffer reference valid for a synchronous call. |
| IRQ / event / RT owner | A maskable hardware interruption / deferred process notification / the owner of the common real-time route. |
| Reader | A borrowed context and operations through which a consumer reads or seeks in a data source. |
| Bind / unbind | Acquire / release a process-local binding to a named provider object. |
| Boot bundle | The callback table and resolved dependencies supplied to a driver's initialization entry. |
| Bulk extent | Physical storage owned by the driver, reached through its bulk callbacks or declared page-zero alias. |
| Copy window | A system-context region temporarily displaying a source or destination physical page. |
| EXE / MOD / ROMFS | A program container / linked driver binding record / immutable recovery filesystem. |
| Frame | The 32-byte synchronous IPC request/reply record. |
| Driver CODE view | Prepared executable backing selected for dispatch, initialization or an IRQ handler. |
| Permanent code/data | Process instructions and state kept visible across every declared zone change. |
| Protocol type | The operation and result vocabulary of a typed object, distinct from endpoint or handle identity. |
| Segment | A named CODE or DATA unit in an EXE, backed by loader-owned physical pages. |
| Startup block | The versioned record at `0080h` carrying the bounded raw argument tail to entry. |
| Store | The ROMFS recovery files visible through `/system`. |
| System file | The image selection and boot policy in `systems/<name>.json`. |
| Veneer | Permanently reachable call glue that establishes a callee's mapping and restores the caller's continuation. |

| To go further | Detailed reading |
|---|---|
| Reproduce a mapping or a reset transition | [Memory and residency](memory.md), [boot and launch](boot.md) |
| Build an image or make an assembly call | [EXE geometry](exe-format.md), [register ABI](abi.md), [application SDK](sdk.md) |
| Implement a provider or handle an interrupt | [Devices and IPC](devices.md), [driver development](driver-development.md), [MOD records](module-format.md), [event and RT ABI](abi.md) |
| Resolve a path or implement file access | [Namespace and handles](vfs.md), [filesystem behavior](filesystem.md), [ROMFS records](romfs-format.md) |
| Draw, play sound or build a terminal application | [Graphics](gfx-sdk.md), [sound](snd-sdk.md), [text UI](tui-sdk.md), [worked tutorials](tutorials.md) |
| Put windows on the desktop | [SDK](sdk.md#windows-on-the-desktop), [tutorial](tutorials.md#6-write-a-desktop-program) |
| Prepare graphics, scores or named resources | [KIMG conversion quality](kimg-quality.md), [CSM language](csm-language.md), [ZTR format](ZTR-Format.md), [KRES programming](kres-sdk.md), [KRES storage format](kres-format.md) |
| Build or debug the system, inspect a failure or take over the machine | [Development](development.md), [monitor](monitor.md), [personalities](personalities.md) |
| Understand the tracker application's screen and controls | [SNTracker UI](sntrack-ui.md) |
