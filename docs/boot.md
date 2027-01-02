# Bootstrap and system launch

## The reset environment

This explains the reset image, SRAM initialization and managed boot lifecycle. [Memory](memory.md) owns page/DAT/stack geometry; [ROMFS](romfs-format.md) owns recovery bytes. Boot uses physical 8 KiB pages throughout.

Boot is a succession of execution environments, each of which establishes the conditions needed by the next. It begins on a bare processor, without the ordinary facilities of an operating system: there is no allocator, process context, usable syscall interface, driver registry or filesystem. By the time the first program begins execution, those facilities must exist and agree on the ownership and visibility of memory.

Two dependencies determine the sequence. First, the bootstrap must establish writable memory without relying on a stack in that memory. Second, the nucleus must load its device drivers before it can rely on external storage. The first problem is solved by the stackless ROM bootstrap and the second by carrying a recovery filesystem in ROM. The resulting system can initialize its own software environment even when the SD card is absent.

It is useful to distinguish the boot image from the boot program. The image contains everything needed to establish the configured system, including its executables and drivers. The boot program is an ordinary executable selected by that configuration and launched after the system is ready. The shell is not part of the early assembly bootstrap.

## Keeping ROM visible

Reset starts at ROM address zero with interrupts disabled by the reset code. The bootstrap cannot use a stack before its SRAM common path is ready. Enabling the DAT must preserve the ROM page supplying the next instruction; ROM writes do not shadow into RAM.

### Establishing the first usable execution environment

Reset starts with `MAP_ENABLE` clear: the first 64 KiB of ROM is visible regardless of the DAT entries. This is **pass mode**, which lets the bootstrap run before it has programmed a usable map. The bootstrap must preserve that instruction stream while programming the translator. If it enables translation with an entry that maps some other physical page at the PC, the very next opcode would come from the wrong storage. Keeping the ROM bootstrap at logical zero allows the other entries to be used to address the bytes being copied.

The lack of a usable stack imposes a less obvious constraint. CALL and PUSH are not simply inconvenient during this phase: they would write into whatever storage the uninitialized stack address happens to select. Even an otherwise correct subroutine would introduce a dependency on memory that boot has not established. The bootstrap consequently performs the early copies and control transfers without stack operations.

The IOC real-time source must also be stopped. Disabling maskable interrupts does not disable an NMI, and an NMI would push a return address before software had an opportunity to respond. The early path establishes a world in which that implicit stack use is not needed before the vectors and stack exist.

```mermaid
flowchart TB
    ROM["Bootstrap running from ROM page 00"]
    ROM --> DAT["Program DAT, preserve fetch path"]
    DAT --> Mapped["Enable mapped ROM execution"]
    Mapped --> Copy["Copy through source and destination windows<br/>ROM source page → SRAM destination"]
    Copy --> Ready["Writable common image ready"]
    Ready --> Common["Jump to common SRAM"]
    Common --> Setup["Install final contexts, mirror state and writable stack"]
```

The critical transition is not simply the point at which RAM has been filled. It is the point at which the executing instructions have moved to a region whose identity will survive the final mapping changes. Common memory supplies that region.

## Boot stages and their owners

[The bootstrap](../boot/start.asm) owns reset vectors, copy mappings, SRAM stubs and C runtime entry. [Boot preparation](../kernel/boot_prepare.c) checks the system map, reserves SRAM and publishes the initial system views. [Kernel main](../kernel/main.c) establishes events, RT and IRQs, then runs driver and launcher policy. The selected system description chooses the drivers, recovery files and boot program. [Production system description](../systems/production.json)

The placement check verifies the reset maps, copy table, prepared boot records and driver bindings against the linked objects. The image packer matches each recovery driver record and `drivers.man` to that exact link. [Kernel placement check](development.md#declare-and-check-kernel-placement)

## Low entry vectors

RST 30h, RST 28h and NMI page-zero stubs connect processes to common gates. Their addresses are [memory/ABI contracts](abi.md), not application entry points. Driver boot/init use the [driver bootstrap interface](../drivers/include/driver.h). The EXE startup block and entry/stack admission belong to [EXE](exe-format.md).

### The low vectors and the shared destination

The processor's RST and NMI entry addresses are logical addresses, regardless of which physical page happens to supply page zero. A process cannot rely on a copy of the nucleus occupying those addresses in its own map. KonaOS constructs low stubs in the relevant page-zero images instead. The stubs reach entry code in the common page, where a context change will not remove the executing instructions.

These vectors provide the bridge between the initial machine setup and later process execution. The bootstrap creates the system's own low-page image; the executable loader will subsequently create the low-page image of each process. Both must agree with the common crossing code. The bootstrap must therefore finish constructing the system vectors before handing off to the normal runtime.

## ROM layout

All page numbers in this table count 8 KiB pages from the first page of the image. They are physical flash pages only when the image starts at flash page 0.

| Image pages | Contents |
|---|---|
| `00h` | Stackless reset/bootstrap, [image header](#image-header) at `00E0h` |
| `01h–02h` | Fixed nucleus |
| `03h–06h` | Movable service and diagnostic CODE and data |
| `07h` | Common image |
| `08h–0Bh` | Loader, object manager and pre-service boot CODE |
| `0Ch–16h` | Driver CODE, canonical DATA, font and cache boot backing |
| `17h–3Bh` | Recovery capacity: 37 pages / 296 KiB |

The recovery store is last, so an image ends with the last page that the store uses. Its largest size is 60 pages: so many lie in SRAM between the fixed pages and the common page, and an image that fits there can also be started there. In flash it lies behind the 8 KiB [boot loader](loader.md), and two pages stay out of it: `3Eh` for settings and `3Fh`, always erased, for closed zones.

### Where the image starts

**The same image starts from any page, in flash or in SRAM.** The bootstrap adds register I to every image page it uses. The Z80 clears I at reset, so an image at flash page 0 starts by itself. A boot loader enters an image elsewhere like this:

| | |
|---|---|
| Mapping | mapped mode, system bank; entry 0 = first page of the image, entry 7 = SRAM page `FFh` |
| I | the first page of the image |
| Interrupts | off, IOC clock stopped |
| Jump | `0000h` |

The bootstrap keeps the place in `kos_image_first`. After it only ROMFS reads the image. An image in SRAM must begin above every fixed page (`C3h` or higher) and end below `FFh`. Boot preparation takes the pages of its store out of the free memory; the pages before the store have been copied and are free.

### Image header

[The packer](../tools/pack_image.py) writes 32 bytes at `00E0h` of the first page.

| Offset | Size | Field |
|---:|---:|---|
| 0 | 6 | `KonaOS` |
| 6 | 1 | format, 1 |
| 7 | 1 | number of pages |
| 8 | 2 | CRC-16 of the image from `0100h` to its end, low byte first |
| 10 | 3 | version |
| 13 | 1 | oldest IOC firmware level that serves this image fully |
| 14 | 16 | label, padded with zeros: the commit, `+` after it for local changes |
| 30 | 2 | CRC-16 of `0000h–00FDh`, high byte first |

Both are CRC-16/CCITT (polynomial `1021h`, start `FFFFh`). Over the first 256 bytes the result is 0, which is a quick check of the header.

The build writes two files: `konaos.img` has the pages of the image alone, `konaos.bin` the same filled up to 512 KiB, for a flash chip or emulator without the boot loader.

The `.bin` file is 512 KiB, with unused bytes filled with `FFh`. The recovery store has a **fixed reserved area** at image pages `17h–3Bh`; its **used extent** varies with the files selected for the image. Adding a driver can change file offsets inside ROMFS and increase the last page used, but it does not move the store's start or enlarge its reserved area.

The [placement declaration](../config/residency.json) supplies ROM backing to the build. Reset uses its generated ROM/SRAM copy table, and the [image packer](../tools/pack_image.py) places bytes using the checked contributions. The packer handles growth as follows:

| Change | Build behaviour |
|---|---|
| The store grows but still fits within 296 KiB | Packing succeeds. More of the reserved area contains files instead of `FFh` padding, and the packer reports the new last page used. |
| The store exceeds 296 KiB | Packing fails with `recovery store is … bytes, capacity …`. The tool exits with status 1 without writing a new image. It does not merely warn, truncate the store or write behind its area. |
| The configured store overlaps the nucleus image or extends beyond the ROM | Packing fails with a layout error; the tool does not shift either region to make it fit. |

The reserved area comes from `KOS_ROMFS_FIRST_PAGE`, `KOS_ROMFS_PAGE_COUNT` and `KOS_ROMFS_CAPACITY` in the [platform memory layout](../platform/zephyr80/private/memory.inc), with matching definitions for the target reader in [memory.h](../platform/zephyr80/private/memory.h). Enlarging or moving it is an explicit layout change, not something that adding a driver triggers automatically. The build checks the configured boundary; it does not choose a new one. A failed pack leaves any existing output image untouched, so that file still belongs to the earlier successful build.

The packer checks the store's outer size and placement; [romfspack.py](../tools/romfspack.py) handles its contents. At boot, the ROMFS reader checks the header's declared image size against the configured capacity, then checks the directory and each file's bounds before any driver loads. The reported last page is build output, not a separate ROMFS field that the reader compares. A malformed store stops boot through the early-console diagnostic path.

[Memory](memory.md#working-images-and-stack-reservations) describes SRAM destinations and stack reservations.

### Why the recovery store stays in ROM

Reaching the KonaOS desktop or recovery shell should not depend on preparing a boot disk, inserting an SD card or keeping a writable filesystem in working order. ROM therefore carries the drivers and programs needed to bring up the configured system. External storage adds applications and user files; it is not a prerequisite for reaching the prompt.

This also solves a practical dependency: the nucleus needs the IOC and filesystem drivers before it can read files from the card. Keeping those drivers in ROM lets the machine start even when the card is missing or unreadable. The monitor and shell remain available to help investigate storage problems.

Keeping files in ROM does not mean copying the whole store into SRAM at reset. The bootstrap copies the declared nucleus, movable CODE and common images because they need to run there. ROMFS files stay in ROM and are read through the memory windows as needed. Required drivers load during startup. The launcher loads the selected root, and other programs load on request. This gives the machine a self-contained route to the prompt without spending SRAM on copies of every stored file.

The [ROMFS specification](romfs-format.md) describes the format and the [memory chapter](memory.md) explains how physical source pages become visible for copying.

## Reset to launcher

The stackless pass-mode path stops the IOC RT source, establishes DAT mappings that keep ROM page zero executable, and copies declared image pages into SRAM through source/destination page pairs. It constructs system page-zero stubs before entering common SRAM. Common setup rewrites final mirrors, selects system context and establishes SP before calls/runtime work.

Runtime initialization copies initialized fixed data and zeros the fixed and movable data runs under their owned mappings. The entire common page is not implicitly cleared: individual subsystems initialize their state. The final handoff checks system page zero, nucleus entries and shared common mapping.

Before services run, boot preparation checks the final DAT mirrors and reserves the image pages. It initializes the prepared views and manager metadata and publishes readiness as the last store. Refusal returns to the common startup diagnostic with IRQs still masked. If it occurs after allocator reservation, startup stops with ownership initialized and service readiness clear. After this boundary, kernel initialization establishes events and the idle RT vector and enables the IRQ executive. VFS validates the recovery store; the loader resolves `drivers.man`, installs the linked driver metadata and invokes required boot and init entries.

Local production starts `/system/kview.exe` directly from ROM. KView starts its file browser, `/system/files.exe`, in the background. Choose **Shell** in the cup menu for a child shell, with or without a card. Type `exit` to return to that desktop.

**To boot the recovery shell**, hold Escape through reset and release it when the prompt appears. The launcher samples the translated keyboard queue once, before the first launch. A leading Escape followed by an empty queue or eight consecutive Escape bytes selects the shell. Other bytes within that sample, including a queued arrow-key continuation, select KView. The probe consumes the sampled bytes. It cannot read physical key state. An absent keyboard endpoint, an empty first read or a visible call error leaves the desktop selected. HID may report a transport failure as an empty queue. The three-Escape serial rescue sequence belongs to a running terminal and is separate from this local gesture.

**To always start with the shell**, set the [setting](settings.md) `root` to `shell`.

**To switch roots**, press Escape in KView with no window open, or choose **Return to Shell** in the cup menu. If programs are open that KView has started, it asks first, because unsaved work is lost. The file browser alone does not count. Programs with windows, among them the file browser, end first. They have five seconds for it, see below. All desktop exits, including startup errors and load refusals, start a fresh `/system/shell.exe`. The shell uses `/fs` when present and falls back to `/system`. Type `desktop` with no arguments to retire this shell and start a fresh desktop. Ordinary root shell exits start another shell. Running `kview.exe` as a command instead starts a child and keeps its parent suspended.

If the root shell cannot load or initialize, the launcher tries `/system/monitor.exe`. Quit with `q` to retry the shell. Failure to load the monitor or a nonzero monitor result stops the machine with interrupts disabled. No failure automatically retries KView.

**The next root starts when the last other program has ended.** This holds after a crash of the desktop as well as after a wanted exit. Programs that are still alive when the root ends get five seconds, for example to save. No program can start in this time. Then KonaOS ends the rest as [KILL](architecture.md#ending-another-program) does, so a hanging program does not block the way back. Only a program that hangs with interrupts off still needs a reset. A desktop that hangs but does not end is not noticed.

The new root can have any process slot, not only slot 0.

The serial production image starts a shell and follows the same shell and monitor recovery rules, with no desktop command available. Early serial diagnostics distinguish a load refusal (`failed`) from a completed result (`exit`).

When the shell launches a child, the synchronous VFS preparation call ends
before the process gate saves the parent's continuation. The saved frame
carries the child launch state, while the temporary VFS request and path
workspace end with preparation. A child exit restores the waiting parent.

### The runtime handoff

When the bootstrap enters common SRAM, the instructions no longer depend on low ROM staying mapped. It can establish the final system page zero and finish the translator state. Both DAT contexts must retain the common page at their highest entry so that the crossing machinery can later use it. Early mapper programming occurred before a writable mirror was available; this is why final initialization explicitly writes the full mirror state rather than assuming the initial values were recorded.

Only after the stack is ready does conventional subroutine execution become safe. The C runtime must then establish the data expected by the linked nucleus. The ROM-to-RAM copy and C initialization are separate activities: one installs the page images and the other initializes the runtime sections according to their link layout. A zero-initialized section has no requirement to carry a full copy of its eventual zero bytes in the ROM payload.

**The common page is not one large BSS.** It contains executable code alongside runtime state, so clearing the whole page would erase code that the system needs. Each subsystem must explicitly initialize the common-page state it owns instead of assuming that the C runtime zeros it.

Reset copies the common image from ROM into SRAM; it does not preserve the previous run's common bytes. Relaunching a program, however, does not repeat that copy or restart the nucleus. A subsystem must therefore reset any per-use state when it releases or reuses it. Missing initialization or cleanup can leave stale flags, counters or pointers that show up on a later use rather than as an immediate crash.

### Establishing the services

The nucleus can now use ordinary calls, but that does not mean it is ready to run applications. Before giving pages to a process or driver it establishes the ownership of its own pages. It initializes interrupt, event and real-time machinery before admitting drivers that may rely on those facilities. At this point the system has a mechanism for managing memory and asynchronous hardware activity, but not yet the configured device services.

The read-only ROMFS solves the remaining bootstrap dependency. Its directory must be admitted before a file is used as executable input. The driver manifest selects the configured images and their order. Reset provides persistent backing for the selected driver objects. The ROMFS loader installs their linked bindings and initialization establishes hardware and service state. These are distinct from the creation of an ordinary child process: a driver remains resident so that its state and endpoints are available after an initialization call returns.

The selected driver's linked objects determine which driver apertures have
backing. The planner emits reset copy pairs and ownership records for those
apertures. A serial-only configuration leaves unused display, cache and
extension pages available to the allocator. Before registering a driver
entry, the loader checks that the selected CODE view and every requested
DATA view appear in the published system records.

The driver sequence is determined by the host configuration. A provider that depends on another service needs that dependency to have been resolved and made available by the time it is initialized. Doing this work during system composition reduces the need for runtime service discovery on the Z80. The [driver image](module-format.md) and [device chapter](devices.md) explain the contracts that make that composition possible.

### Launching the first program

Each root process starts with fresh standard channels. A local system opens
the keyboard and VIDEO independently. A serial-only system binds both
directions to the configured serial port. The shell and monitor initialize
their SDK session before issuing display operations. A local root takes
exclusive ownership of a reset display and initializes its own parser and
cursor. A serial root writes terminal text without resetting the remote
display. The rescue input owner and tee setting last for the boot.

The launcher does not simply jump into a shell embedded in the nucleus. It resolves and loads the configured executable through the established execution machinery. The loader gives the program its primary pages, constructs its startup environment, and prepares any segment objects. The program runs in the working context with its own stack and the shared high page. At this point the same ABI that a subsequently launched application uses is available to the shell.

```mermaid
sequenceDiagram
    participant Boot as Bootstrap
    participant Kernel as Nucleus
    participant Drivers as Drivers
    participant App as Application
    Note over Boot: ROM fetch
    Boot->>Boot: Copy images into SRAM
    Note over Boot: Common SRAM
    Boot->>Kernel: Enter C startup
    Kernel->>Kernel: Reserve pages
    Kernel->>Kernel: Initialize IRQ, event and RT machinery
    Kernel->>Kernel: Validate ROMFS
    Kernel->>Drivers: Load manifest and install prepared bindings
    Drivers->>Drivers: Initialize services
    Drivers-->>Kernel: Return
    loop Each boot-program launch cycle
        Kernel->>Drivers: Bind root standard channels
        Kernel->>App: Load selected root EXE
        alt Program loads
            Note over App: Desktop, shell or selected program
            App-->>Kernel: Exit
            Kernel->>Kernel: Select next program using after-exit policy
        else Load fails
            Kernel->>Kernel: Select recovery shell or monitor, halt on monitor failure
        end
    end
```

This arrangement separates recovery and launch policy from the implementation of the kernel. A replacement boot program can be selected by the system description without becoming part of the stackless reset code. A load failure is likewise a launcher-level event: the system may still possess a functioning nucleus and driver set and can attempt the next configured recovery program.

### What to inspect at each boundary

| Last usable context | Expected observation | What becomes safe next |
|---|---|---|
| Pass-mode ROM | The next opcode remains on bootstrap ROM when translation starts. The IOC RT source is stopped. | Copy through independently selected ROM and SRAM entries. |
| Bootstrap copy map | The copied image pages have their declared SRAM backing. System low stubs exist. | Transfer instruction fetch to common SRAM. |
| Common SRAM | Both mirror arrays describe the final mappings and SP is established. | CALL, PUSH and C runtime initialization. |
| System context | Page ownership, idle RT route and IRQ infrastructure exist. | Validate recovery metadata and call driver boot/init. |
| working context | Entry, permanent stack, startup block and shared common are visible together. | Start the selected EXE and use the gates. |

At a reset failure, record the last completed boundary. A ROMFS diagnostic already implies successful SRAM handoff and C startup. A shell-load diagnostic also implies that required driver initialization completed. Those observations narrow the fault before a monitor command is available.

## Conditions for a safe handoff

No CALL/PUSH or implicit stack use is allowed before stack setup. The IOC RT source remains stopped while the bootstrap cannot service NMI. The low vector bytes and common crossing code must remain executable across context changes.

Mirror-first updates are mandatory once common SRAM is available. Early boot writes performed before RAM can store mirrors are the documented exception, repaired by final common setup. Drivers are loaded only after recovery metadata validates. Bootstrap/runtime state and permanent region bounds must agree with linked placement.

## Panic, fallback and reboot

Corrupt recovery metadata produces an early serial diagnostic with the ROMFS status, DAT control mirror and available header bytes, then panics before driver loading. A missing required driver or a nonzero initializer status prints the driver's name and stops before launcher entry. A terminal boot refusal leaves earlier RAM reservations and installed services in place until reset. The polled early console remains available for these diagnostics.

The reboot syscall requests IOC reset: missing IOC is `ENODEV`, RT ownership can refuse it, and a returning reset attempt is `EIO` regardless of provider result. It does not locally jump to ROM or prove every peripheral has stopped.

### Power-on, reboot and returning to the console

Several paths can bring the prompt back, but they do different work.

| Path | What restarts | What restores the devices |
|---|---|---|
| Power-on (cold boot) | The CPU starts in pass-mode ROM; bootstrap copies the SRAM images and the nucleus loads its drivers. | Each driver programs its device during initialization. |
| IOC-requested reboot (warm hardware reset) | The controller resets the CPU into the same ROM bootstrap without a power cycle. The SRAM images and nucleus are initialized again. | Driver initialization sets up the devices again; it must not assume that every peripheral register or VRAM byte has returned to a power-on value. |
| Application exits to its parent | The nucleus and drivers keep running; the saved parent, usually the shell, resumes. | The parent reattaches to a healthy terminal or prepares a fresh prompt after display displacement. |
| Boot program exits and the launcher starts another cycle | A fresh desktop, shell or monitor starts, while the nucleus and drivers keep running. | Handle cleanup runs on exit. The new root opens a fresh SDK session. |

A cooperating text child yields its drawing handle while a guard preserves
the display. The parent validates the returned terminal state before it
resumes drawing. A direct graphics client can instead change the VDP mode,
registers and VRAM. Releasing that exclusive handle or exiting the process
resets the provider and invalidates the saved display epoch. The SDK sets
up the terminal mode and fonts for the fresh prompt. A failed reset can
leave VIDEO unavailable.

`SYS_REBOOT` takes a different route: it sends the IOC reset request directly. It does not first exit the process, release all handles or run a general console/device restoration sequence. A program that needs to give a device back while the system is still running must release it itself. After a successful hardware reset, bootstrap and driver initialization rebuild the environment. The distinction matters because resetting the CPU is not the same operation as restoring a device for a still-running shell.

### Recovery is not a single fallback

It matters where boot fails. Before common memory and the stack exist, software cannot be invoked to inspect the machine. A failure during nucleus initialization occurs in a different environment: code and writable memory exist, but the configured console and filesystem providers may not. The polled early serial path is valuable precisely because it requires fewer dependencies than those providers.

A required driver failure is not equivalent to a missing shell. Continuing after an essential provider fails would present later programs with a configuration that the system never successfully established. A shell load failure, by contrast, occurs after the launcher is reached and allows a monitor to be attempted using the already established environment. This explains why the production system has both a fatal boot path and a program-level fallback rather than treating every failure as a reason to start the monitor.

Once programs are running, reboot is another boundary: it requests the hardware controller to reset the machine, not a software return to the bootstrap's first address. Jumping to ROM without resetting the mapper, device state and real-time source would not recreate the conditions assumed by reset code. The documented errors distinguish a request that cannot be issued from an attempt that fails to reset the machine.

## Early console and image capacity

Copy units and recovery capacity are fixed by platform constants. Stack reservations and packed-common ceiling are [separate memory constraints](memory.md#linked-budgets). The early console has bounded polling and can drop characters; its output is diagnostic evidence, not a lossless transport guarantee.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Reset/runtime source](../boot/start.asm) | Stackless copy and handoff |
| [Main](../kernel/main.c) | Initialization, failure policy and launcher |
| [ROMFS reader](../kernel/romfs/romfs.c) | Store admission |
| [Driver loader](../kernel/driver/driver_loader.c) | Linked bindings and boot/init |
| [System generator](../tools/systemgen.py) | Configured program and store manifest |
| [Image packer](../tools/pack_image.py) | ROM placement and capacity refusal |
| [Reboot implementation](../kernel/syscall.c) | IOC reset request |

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [Recovery format](romfs-format.md) · [Driver image](module-format.md) · [Monitor](monitor.md)
