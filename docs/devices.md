# Devices, IPC and hardware ownership

## Resident providers

This explains persistent driver responsibilities, synchronous IPC and device ownership. [Driver callbacks](../drivers/include/driver.h), [protocol operations](../abi/kos/protocol.h) and specialized ABI headers own exact declarations/records. [MOD](module-format.md) owns image bytes/lifecycle; [driver manifests](../drivers/manifests.md) own selected publications/dependencies.

A device service is a persistent part of the system, but it does not have to occupy the logical address space of every program that uses it. The nucleus keeps the routing and ownership information needed to find the service; the driver keeps the state needed to operate the hardware. When a program calls a device, the system establishes the driver's execution environment for the duration of the request.

This architecture is particularly useful on a machine whose peripherals have stateful interfaces. A video controller has a current mode and register state; a storage controller has outstanding command and file contexts; a keyboard has queued input. It would be wasteful for each application to discover, initialize and maintain all of those devices. Equally, making every pixel or byte of direct output a nucleus operation would consume CPU time and resident memory. KonaOS therefore combines a small routing and ownership mechanism with coarse-grained service operations and negotiated direct access where appropriate.

The separation into a nucleus and prepared driver views is an execution boundary, not a security boundary. All code is trusted. A driver can rely on the nucleus to resolve a caller's buffers and restore its mapping, while the application can rely on the driver to implement the protocol without knowing the physical pages or ports used internally.

## Calling a driver

A program calls a driver with the channel call, `RST 20h` on a bound handle ([registers](abi.md#channel-calls)). The fixed dispatcher maps the endpoint's CODE at system entries 3–4 and its declared DATA at entries 5–6 and enters its handler with the caller, operation, object, argument words, buffer word and a request token. Fixed and common services remain available. The token copies resolve the caller's buffer through the pages captured at entry. Exclusive device handles authorize direct SDK port paths; they do not assign a fixed physical bank.

### From a publication to a running endpoint

A protocol is the vocabulary of operations understood by a class of objects. A publication gives an object a name in the namespace. An endpoint is the actual dispatch destination that implements the protocol; an object identity distinguishes the particular instance to which the request applies. For example, the controller driver can publish two gamepad objects without needing two copies of its dispatch code. Similarly, two open files have different instance state even though the same provider implements their READ operation.

The application binds a publication and receives a process-owned handle. Subsequent requests use that handle, which lets the nucleus identify the endpoint, instance and protocol without repeating path lookup. Drivers also receive resolved dependencies from system composition; a driver need not bind the public path of another driver afresh on every invocation.

```mermaid
sequenceDiagram
    participant Process as Process
    participant Kernel as Nucleus
    participant Driver as Resident driver
    Process->>Kernel: BIND path
    Kernel->>Kernel: Resolve publication
    opt Acquisition required
        Kernel->>Driver: Acquire object
        Driver-->>Kernel: Acquisition result
    end
    Kernel-->>Process: Handle and protocol type
    Process->>Kernel: RST 20h on the handle
    Kernel->>Kernel: Check the channel row: endpoint and object
    Kernel->>Kernel: Capture the caller buffer's pages
    Kernel->>Driver: Map CODE and DATA, enter the handler
    Note over Driver: Call dependency as needed<br/>Copy or borrow through the token
    Driver-->>Kernel: HL result, DE/BC reply words
    Kernel->>Kernel: Retire the request, select the working bank
    Kernel-->>Process: Result and reply words
    Process->>Kernel: UNBIND
    Kernel->>Driver: Release notification
    Note over Driver: Restore device policy
```

The outermost invocation uses the fixed driver stack. System entries 3–4 hold the current CODE view. Entries 5–6 hold the required DATA views. Nested driver calls can retain canonical state across CODE changes.

A nested invocation (`kos_ipc_call`) is still a distinct request with its own slot, token and lifetime. The kernel must be able to distinguish the returning inner call's temporary resources from those belonging to the outer invocation. A driver with a single scratch buffer cannot safely call back into its own endpoint simply because its instructions remain mapped; the endpoint's reentrancy declaration and depth limit establish which call patterns are supported.

## Published devices

| Driver/publication | Responsibility | Depends on |
|---|---|---|
| SIO `/dev/serial/0` | Serial protocol, bounded I/O and exclusive direct-port ownership | — |
| IOC `/dev/ioc`, `/dev/rtclock` | Controller command/reply transport, bulk transfers and RT-clock ownership | — |
| HID `/dev/input/keyboard`, `/dev/input/mouse` | IOC-backed keyboard/mouse reports | IOC |
| V9958 `/dev/video` | VIDEO protocol, exclusive graphics and guarded display preservation | — |
| IOC-FAT `/fs` | FILE/DIR/metadata and block/path caches over IOC | IOC |
| TIMER `/dev/timer` | Counter/rate/event subscriptions over CTC | — |
| SOUND `/dev/sound` | SN76489/AY/DAC capabilities, direct information, batches and release/reset | — |
| JOY `/dev/input/joy/0`, `/1` | Controller port sampling | — |

Production selects separate keyboard, display and serial providers in [its system description](../systems/production.json). The dependencies above are endpoint classes resolved from the selected [driver manifests](../drivers/manifests.md); “—” means no dependency on another driver, not no hardware requirement. Dependency selection is a build choice; required-driver failure is not runtime fallback.

## Request tokens, copies and borrowing

The [channel-call ABI](../abi/kos/ipc.h) owns the buffer word, directions and the two result channels; the [driver interface](../drivers/include/driver.h) owns the handler registers and the services below. A call captures at most one bounded caller buffer for one synchronous request. The handler names it only by the request token in IX, and every service checks the token, direction, offset and length against the capture before it touches a byte.

`kos_copy_in` and `kos_copy_out` move bytes between the buffer and provider memory through one borrowed data window per caller page. `kos_bulk_copy_out` delivers bytes from the driver's cache extent straight into an OUT buffer. `kos_borrow` maps the caller page holding part of the buffer into the DATA window the endpoint does not declare and returns its window address, clamped to that page. An address remains usable until this request replaces or releases its loan, or returns. The bulk callbacks in the `driver_api` table move bytes between the driver's own cache extent and its hot memory.

Nonreentrant active endpoints refuse recursion unless declared reentrant. Nested calls have a four-level limit. The copy services and `kos_ipc_call` return `EBUSY` in an IRQ handler. `kos_borrow` returns NULL there, and `kos_borrow_release` is a foreground-only operation. Token values may be reused when another request enters the same slot. Retain a token only while its request is live.

### Why the token is not a pointer

A caller may have an extended-memory view open when it requests a transfer. Consider a caller passing a 32-byte destination at `9FF0h`. Sixteen bytes lie at the end of one logical page, and sixteen at the beginning of the next. Neither page need be the corresponding primary page of the process, and the two physical pages need not be contiguous. Once the driver CODE view is selected, the numeric address `9FF0h` belongs to that view. The captured request still names the caller's physical pages.

The nucleus resolves this problem at the crossing. It records the buffer's length, direction and the two physical pages it can touch in the request's slot. A driver receives the token rather than a pointer. When it wants to return bytes, `kos_copy_out` checks that the token names a live request whose buffer permits output and covers the range. It copies the first sixteen bytes through one physical page and the rest through the next, borrowing a window for each and restoring it before returning to the driver.

Direction is defined from the perspective of the caller. A write to a device supplies IN data; a read from a device supplies OUT storage. A nested service can forward a sub-range of its own request (the buffer word's forward bit) without turning the caller's buffer into driver-owned state. The synchronous lifetime is what makes this feasible: a token does not name a buffer after its request has returned.

### Choosing between copy, bulk storage and borrowing

Drivers have three related but different ways to move larger data:

* A token copy moves bytes between the caller's buffer and driver-accessible storage. It is the general path for noncontiguous physical pages and mapped application zones.
* Persistent driver bulk storage lets a provider retain data, such as cached filesystem blocks, between requests. A bulk copy can deliver bytes from that storage to the caller without first staging them in a second hot buffer.
* A borrow makes one page of the caller's buffer visible in a driver DATA window. A receiving service can write directly into it instead of receiving into a scratch buffer and copying afterward.

The protocol operation defines the accepted transfer forms; a driver chooses copy, bulk access or borrowing internally. The operation's length, direction and ownership requirements still apply, with additional checks for each mechanism. Between drivers, a provider caller may instead name a block in the shared driver state by its driver-domain address (the IOC direct form); application buffers are never named this way.

Borrowing changes the mapping, not ownership. The caller still owns the physical page; the driver holds only a temporary right to access a bounded span during dispatch. End the loan before an incompatible remap. A valid new loan can replace this request’s existing loan. An inner request cannot replace an outer loan. Returning retires only the current request’s loan.

The benefit of a borrow depends on the geometry of the original buffer: it covers one page at a time. It is not a general DMA mechanism and cannot make an arbitrary application pointer valid in the driver map. The copy path is necessary even where the common case can avoid it.

## Device operations

These tables give each operation's registers (B is the operation number) and buffer. A buffer is the call's whole buffer: its length is the transfer length. Directions refer to the caller: IN supplies bytes to a service and OUT receives them. HL returns the result; small replies travel in DE and BC. [protocol.h](../abi/kos/protocol.h) is the exact reference.

### Serial console and direct serial

SIO bounds its waits. A timeout after a prefix can produce a short count. INFO supplies the data and control ports individually. While a direct holder owns the channel, even rescue-console polling must leave the ports alone. Releasing a direct hold reapplies channel setup and drains the receive FIFO.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KSIO_OP_PUTC` | 0 | E = byte | 0 or `-KOS_ETIMEDOUT` |
| `KSIO_OP_WRITE` | 1 | IN buffer | bytes written |
| `KSIO_OP_POLL` | 2 | — | 1 when a byte is pending, else 0 |
| `KSIO_OP_GETC` | 3 | — | byte 0-255, or `-KOS_EAGAIN` |
| `KSIO_OP_READ` | 4 | OUT buffer | bytes drained |
| `KSIO_OP_INFO` | 5 | OUT buffer of at least `KSIO_INFO_SIZE` bytes | 0; the buffer holds the flags (`KSIO_CAP_DIRECT_IO`), the data port, the control port and the baud rate, little-endian |
| `KSIO_OP_RESCUE_GET` | 8 | — | foreground rescue word |
| `KSIO_OP_RESCUE_SET` | 9 | DE = rescue word | 0 or `-KOS_EINVAL` |

The [rescue word](../abi/kos/protocol.h) retains the input owner, mirror flag, partial escape count and one optional byte across clients. Its operations remain available to the foreground client during direct serial use and never touch a port. Only the client decides whether a byte changes ownership. A direct hold still suppresses polled data traffic and counts dropped output.

### IOC command and bulk lanes

A command reply can admit one bulk phase only when the request class supports it and the READY record supplies a valid direction, transfer id and length (1–512 bytes). An ordinary reply of the same size leaves the lane idle. The driver refuses competing operations until the admitted phase finishes. A bulk write needs a successful DONE with the matching transfer id. On malformed replies, mismatched completion or timeout, the driver releases the lane and clears admission. Link recovery precedes the next command. A successful transport exchange can still carry a controller refusal.

The direct form, for provider callers only, names a block in the shared driver state at HL instead of a buffer.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KIOC_OP_COMMAND` | 0 | E = request type, D = DATA length (0-24); the DATA is the IN buffer's first D bytes (direct form: the block at HL) | 0; reply DE = the 29-byte reply frame's driver-domain address, reply BC = reply type, STATUS in the high byte |
| `KIOC_OP_REPLY` | 1 | DE = offset in the stored reply frame (0-29); OUT buffer | bytes copied from the stored reply |
| `KIOC_OP_BULK_READ` | 2 | OUT buffer of 1-512 bytes (direct form: DE = length, HL = the block) | the length |
| `KIOC_OP_BULK_WRITE` | 3 | IN buffer of 1-512 bytes (direct form: DE = length, HL = the block) | the length |
| `KIOC_OP_STATUS` | 4 | — | the semantic status word (`KIOC_STATUS_*`) |
| `KIOC_OP_READY` | 5 | — | 1 when the link is up and no recovery is pending |
| `KIOC_OP_COMMAND_READ` | 6 | direct form only: E = type, D = DATA length (0-20), HL = the request block holding the DATA, the capacity word and the receive address | the bulk length, 0 when the reply admitted no bulk phase; the READY is refused (`-KOS_EINVAL`, the link recovers before the next command) unless it admits at most the capacity and echoes the request's DATA 2-5 (the FS2 offset) at its DATA 4-7, all checked before the first payload byte is stored |
| `KIOC_OP_RT_CLOCK` | 7 | DE = rate in Hz, 0 stops; L = lane gap µs, H = guard µs (0 for the defaults) | 0; `-KOS_EINVAL` without the `/dev/rtclock` hold or for a rate the controller refuses, `-KOS_ENOTSUP` for firmware without the RT clock |

#### The IOC as a transport

The IOC driver exists below the filesystem and input protocols. It carries commands, replies and bulk bytes across the CPU-to-controller link; it does not understand directory names, a file's logical cursor or a keyboard's text semantics. Those belong to the services that use the transport. The two synchronous SIO lanes make a distinction between the small command exchange and the larger byte transfer it may authorize. Command framing, sequencing and CRC checks establish that the reply belongs to the exchange that was initiated. They do not establish that an arbitrary service command succeeded.

Preserving synchronization is part of the normal operation. Resetting a channel or unnecessarily re-entering receive synchronization during an otherwise valid transaction can lose its established character boundary. A transport fault is different: the driver abandons the outstanding admission and recovers the link before starting a fresh exchange. The application does not need to reconstruct SIO state itself.

#### READY/DONE is an admission protocol

A bulk transaction has a lifetime that extends beyond the first command reply. It begins only when the request class permits it and the validated READY fields admit a specific direction, length and transfer identity. A reply merely resembling a READY in size is not enough. Otherwise an ordinary eight-byte semantic reply could leave the transport expecting a data phase that the controller never intended.

```mermaid
flowchart TB
    Idle["IDLE"] --> Command["Send command and validate matching reply"]
    Command -->|Ordinary reply| Idle
    Command -->|Valid READY| Ready["Bulk phase admitted<br/>Transfer id, direction and length checked"]
    Ready -->|Read| Read["Receive admitted data"]
    Read -->|Complete| Idle
    Ready -->|Write| Write["Send admitted data"]
    Write --> Done["Wait for matching DONE"]
    Done -->|Confirmed success| Idle
    Command -.->|Malformed frame, mismatch or timeout| Clear
    Read -.->|Transfer failure or timeout| Clear
    Write -.->|Transfer failure or timeout| Clear
    Done -.->|Malformed frame, mismatch or timeout| Clear
    Clear["Release lane and clear admission"] --> Recovery["RECOVERY"]
    Recovery -->|Link recovered, fresh command| Command
```

The receiving buffer must be admitted before the first bulk byte is stored. COMMAND_READ is useful to a provider client that can name a receive block in the shared driver state, because the command and bounded data reception can then be one operation from that client's perspective. Capacity, direction and the echoed offset identify the data expected by the consumer; accepting bytes for a different file position would corrupt an apparently successful read.

Sending all the bytes of a write is not the same as having the controller accept them. A matching successful DONE is required. This distinction propagates upward to IOC-FAT's write result and cache policy. When a transfer fails, a stale READY or mismatched DONE must not be reused by the next call. Recovery restores transport state; it does not roll back a provider operation or prove that bytes already received had no effect.

KonaOS requires the reply-grant IOC firmware or matching MAME build.
Command request STATUS `80h` asks the controller to hold reply clocks
until the host is ready. The driver waits for a `/DCDB` offer with the
caller's interrupt policy, then masks IRQs, asserts `/RTSB` with TX off,
waits for `/DCDB` to drop and releases RTS. This prevents a timer ISR
from filling the three-byte FIFO before the marker is read. The short ACK
and byte waits are bounded. Older hosts can still send STATUS zero to
the updated controller. There is no automatic retry in legacy mode.

The controller can also be late to take a request. It services USB between two
commands, with `/DCDB` asserted. The driver waits about 1 ms with interrupts
off for the first clock, then withdraws RTS, lets interrupts run and offers
the same request again, up to 250 times. Its first byte stays in the
transmitter. Only after that does the link count as lost, and recovery resets
the lane and runs LINK_SYNC.

The command and bulk loops also coexist with asynchronous hardware activity. Some port sequences must be protected from maskable IRQ interference, but NMI is not disabled by DI. The real-time clock and transport therefore have an explicit coexistence requirement; timing-sensitive data movement must respect the real-time path rather than assume that disabling maskable interrupts makes every interval uninterrupted. See the [audio chapter](snd-sdk.md) for the foreground and NMI split.

### Keyboard

The keyboard ring buffers bytes, including control and VT100 sequences. The driver first serves available bytes. When the controller signals pending input, it requests only what it has room to retain because the controller dequeues the bytes it sends. An empty or failed fetch backs off so a dead link cannot monopolize console polling.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KHID_OP_READ_TEXT` | 0 | OUT buffer, its length the maximum | bytes transferred (0 when empty) |
| `KHID_OP_POLL` | 1 | — | 1 when a byte is buffered |
| `KHID_OP_GETC` | 2 | — | byte, or `-KOS_EAGAIN` |
| `KHID_OP_READY` | 3 | — | 1 when the link to the IOC is up now; 0 may become 1 later |
| `KHID_OP_HINT` | 4 | — | 1 for buffered text or a usable pending doorbell, without fetching |
| `KHID_OP_TYPE` | 5 | IN buffer | bytes that had room in the ring behind the waiting keys, 0 if it is full |

`KHID_OP_TYPE` adds bytes as if somebody had typed them. The ring holds 16, so KView pastes a long text in pieces, one for each tick.

#### Input buffering and polling policy

[Application scheduling](architecture.md#scheduling-and-ownership) samples the [driver status leaves](../drivers/include/input_ready.h) only after a provider has finished and restored its register selection. Under DI the kernel maps the shared driver state, examines selected routes and restores DATA5. A buffered keyboard byte qualifies immediately. An idle IOC lane permits the same external-status reset and RR0 read as KHID_OP_HINT. Busy leaves the penalty intact. A real doorbell release clears penalty and backoff. A held serial port receives no probe. Otherwise the serial leaf reads only RR0 RX availability. Neither leaf fetches a byte. Sustained serial reception requires exclusive mode because the receiver is polled.

The inherited HID console also scans the serial lane for the triple ESC rescue gesture. A serial owner with a retained byte qualifies even if the hardware FIFO is now empty. While serial owns the console, a pending HID key qualifies only a separate direct HID reader. Each physical hint wakes at most one matching waiter in queue order. Only the foreground console changes the rescue state.

A normal level qualifies at the next safe 6.4 ms check. The foreground retry becomes eligible after 64 ticks on a healthy route, or 16 ticks when the route cannot be probed, a HID request failed or the keyboard is in backoff. When a HID sample reports a fault, it shortens outstanding long HID waits. A console under serial rescue no longer samples HID on its own. If a separate direct reader still samples it, both readers share that shorter retry. Plain serial keeps its own deadline. After an asserted fetch fails, the driver suppresses new commands for 4, 12, 28, 60, 124 and finally 252 foreground calls on successive failures. A released signal clears that penalty immediately. A failure still forces the short retry until the next healthy foreground poll.

A missed check leaves a queued byte visible at the next one. If all fast checks miss it, a foreground retry can still see a valid level. A permanently false signal also defeats the foreground poll. Retrying cannot reconstruct data lost after the controller dequeued it.

Input arrives independently of the process that eventually consumes it. The keyboard driver's ring decouples controller fetches from individual application reads, so an interactive client can poll or ask for a bounded string without requiring a new controller exchange for every byte. Because a controller fetch consumes input, the driver's available ring capacity constrains the request. Fetching more than the available space would lose bytes before a caller could read them.

A lack of input is ordinary, not exceptional. A busy polling application also needs bounded behavior when a controller is absent or the link is degraded. Backoff separates the absence of useful input from continuously repeating an expensive failed transaction. The console and direct input clients use the same typed service vocabulary rather than each interpreting the transport's signaling independently.

### Mouse

Motion is relative. Each successful report consumes accumulated controller motion and includes held buttons and press edges. The application or SDK tracks position, scaling and clipping. Keyboard buffering and mouse backoff have independent state.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KMOUSE_OP_READ` | 0 | OUT buffer of at least 9 bytes | 0, the 9-byte report in the buffer |
| `KMOUSE_OP_READ_EDGES` | 1 | Same buffer | Released-button bits, zero before level 77 |

The pathless channel controls `KOS_MOUSE_NOTIFY_ON` (6Bh) and `KOS_MOUSE_NOTIFY_OFF` (6Ch) select and release one live mouse tag. Repeating ON on that tag is harmless. While claimed, another process cannot take its report. Ordinary COMMAND and COMMAND_READ traffic through either `/dev/ioc` or `/dev/rtclock` receives EINVAL for the provider-only 13h and EBUSY for a claimed legacy mouse read (12h).

The [driver](../drivers/hid/hid.c) checks the existing PING firmware byte before using 13h. Reset enables keyboard notification and disables mouse notification. A one-byte mask selects keys (bit 0) and mouse (bit 1). The three-byte service adds free keyboard capacity and a mouse-take flag. Maximum capacity is 16 without a mouse take or 13 with one. Other lengths, reserved bits, excessive counts and invalid flags fail before any take. Reply 93h supplies remaining causes, key count and drop count, then the optional nine-byte report with a release byte, then the transferred keys. The controller inhibits each remaining cause. The host retains these causes independently of the line until the next valid snapshot. A keyboard read with retained keys therefore works even after disabling the mouse.

A zero-take visit classifies a shared signal without consuming input. Pending mouse activity alone cannot keep waking a keyboard reader. Each axis and the wheel saturate at ±32767. Opposing deltas can cancel while activity remains pending. Button edges accumulate separately. A report with no movement and unchanged held buttons is silent. A healthy POINTER deadline uses the same zero-take visit to restore the mask after a controller reset. With no pending cause the client stays asleep. Failed or unconfirmed service keeps a short retry. A reset destroys the controller's earlier data, and a lost response after a destructive take cannot restore transient edges.

### V9958 terminal and direct graphics

The foreground [terminal](sdk.md#foreground-presentation) draws through libgfx. VIDEO owns hardware initialization, exclusive rights, IRQ release and the display generation. The old terminal byte, character, record, information and pointer operation numbers remain unavailable.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KVIDEO_OP_SEND` | 0 | E = the VIDEO operation; IN buffer for the five streaming ones | 0 or negative |
| `KVIDEO_OP_RESET` | 3 | — | 0, or `-KOS_ENODEV` |
| `KVIDEO_OP_DIRECT_INFO` | 6 | OUT buffer: a `struct kvideo_direct_info`; only to the exclusive holder | 0, or `-KOS_EBUSY` |
| `KVIDEO_OP_EPOCH` | 8 | — | display generation or `-KOS_EIO` |

#### Drawing and preservation

Only the exclusive drawing channel can obtain direct graphics information or register for frame interrupts. Clients must finish all CPU transfers, hide transient sprites and stop asynchronous drawing before a guarded yield. Use the supported bitmap mode with hardware WAIT enabled. A program enabling frame interrupts must select status 0 for acknowledgment and mask changes to the two-byte control latch. The provider turns off frame interrupts under a protected register pair before dropping the claim. It waits for command completion on a healthy yield. A stalled engine can block indefinitely.

A [lifetime guard](vfs.md#from-bind-to-exit) keeps a quiescent bitmap intact across a gap in drawing ownership. While preserved, VIDEO rejects ordinary mutations. After reacquiring drawing rights a client checks the generation and its independent session identity before trusting any pixels. A current or former subscription in the same hold forces destructive cleanup on yield. Ordinary drawing close, exit with live drawing rights, and abandonment of the final guard while yielded restore a clean display and advance the generation. An uncertain IRQ release or generation overflow prevents new acquisitions until reboot.


#### A terminal implemented on graphics hardware

The terminal is not a hardware character generator exposed directly to applications. It uses the V9958 bitmap and command facilities to present a character-cell interface. Character bytes are interpreted as printable glyphs or controls, and the renderer turns cells into packed VRAM pixels. A six-pixel-wide glyph in the 512-column four-bit mode occupies three whole bytes per scanline. Font and expansion data can therefore generate the cell's packed bytes without reading neighbouring pixels back from VRAM. Runs of glyphs amortize video-address setup across several cells.

Scrolling is a particularly important example of hardware-aware policy. Instead of copying every visible row upward whenever a line is added, a circular bitmap can change the display origin. The renderer clears newly exposed rows and uses the VDP for the areas that must retain their position. Logical terminal coordinates and the physical scanline at which a cell resides are consequently distinct. Cursor and pointer placement must account for the origin; sprites allow those indicators to be moved without reconstructing all the pixels beneath them.

The SDK validates an entire semantic stream before changing cells. It renders TEXT, INVERT, SCROLL and final STATE records locally. Serial output and mirrored sessions require ANSI instead. A fresh root resets the ordinary device before its first direct command wait, then acquires separate guard and drawing rights. A healthy invited child skips reset and restores local mode metadata only after independently validating the preserved session.

### Text programs below the menu bar

KView can start a text program below its menu bar. Two programs then draw on one display: the program its text, KView the bar, the menus and the pointer. KView keeps the exclusive VIDEO claim. The program gets the port record from the **screen place**, at most 64 bytes in common memory at `EF40h` that every program sees at any time. [kos/screen.h](../abi/kos/screen.h) describes the fields. The kernel only clears the place at boot.

- **Finding out.** The SDK's terminal looks at `place` when it first opens the console. Below the bar it has 25 rows of 85 columns instead of 26, and uses the colours of the desktop. Programs ask for the size and need nothing else.
- **Start.** The SDK's terminal sets `begun` when it opens the empty text area. Until then KView shows the hourglass, at most ten seconds.
- **Lock.** One `SRL (HL)` takes the lock, so no other program can come in between. Each holder keeps it for one run of text, one scroll or one pointer move, and lets the command engine finish first. KView sets `want` to be next, and keeps the lock while a menu is open. The program then sleeps at its next output. If a program ends with the lock, the next one gets it after about a second.
- **Keys** go straight to the program. While `menu` is set KView reads them, and console input in the program reports no key.
- **Menus and mouse.** The program in front says in `app` what it uses. Its menus lie from byte 128 on in the page `KOS.TERM`, and `news` tells KView to read them. A choice or what the mouse does comes back in `event` and the fields after it, one at a time: KView writes the next one after the program has set `event` to zero. A program that leaves a command there for three seconds gets the question whether to stop it. [libtui](tui-sdk.md#menus) does all of this for its programs.
- **Copy and paste.** Where the program does not use the mouse, KView lets the user select text. KView does not know the characters. It reads the pixels back and looks for each cell in the letters of libgfx, also in reverse. Pasted text goes to the keyboard ring.
- **Scrolling** moves the display through the circular page, and the bar with it. The new row is cleared while still hidden, the bar is copied to its next place after the beam has passed it, and the display moves during the retrace.

Only KView and the SDK's terminal use the lock. Other programs use the console calls.

#### Programs that need the whole display

Graphics programs and programs built with an older SDK cannot run below the bar. `console_run` and `console_run_extent` recognize them by the missing `EXE_FLAG_TEXT` in the [EXE header](exe-format.md), and step aside for them:

1. The launcher sets `away` and notifies KView with `KOS_SCREEN_WAKE`. KView waits until its menu is closed and keeps the 200 lines of text with one bit for each pixel, 12,800 bytes in two pages. Then it closes its drawing, gives up the mouse and clears `place`.
2. The launcher claims the display like any program without a desktop, and starts the child from there.
3. After the child, text that it has left stays until a key is pressed. Then the launcher releases the display and clears `away`. KView draws the bar and the text and sets `kept` and `place`. The launcher goes on where its cursor was.

A program started with `KOS_START_EXCLUSIVE` always gets the whole display, because KView stands still. `run` and `kos_exec_options` do not step aside. Without two free pages the text is lost: `kept` is zero then, and the launcher gets `CONSOLE_FRESH` and an empty screen. One bit per pixel knows only ink and paper, so a picture among the text, such as the logo of the shell, loses its other colours.

### Console composition

The SDK selects standard input and output separately. A local console uses INPUT for typed keyboard service and VIDEO for display. SERIAL retains the rescue gesture prefix, held byte, owner and sticky tee across processes. The foreground scanner and renderer implement policy. Serial-only presentation needs just SERIAL. See [foreground presentation](sdk.md#foreground-presentation) for launch and retirement.

### Controller ports, timers and sound

JOY publishes two objects served by one endpoint, an assembly handler that takes the registers directly. READ (E = the pad) returns the selected controller's active-low byte in reply E; INFO returns the pad count and the two ports in the reply words. The SDK decodes directions, buttons or keypad states; an idle byte can also indicate an absent pad.

The CTC timer exposes NOW (0), INFO (1) and EVENT (2). NOW combines a tick count and down-counter, retrying if a tick changed between readings, and returns the count in reply DE (low) and BC (high). INFO writes the units needed for conversion to an 8-byte OUT buffer. EVENT programs a subscribed event period from DE (low) and HL (high), with zero stopping it. Applications that need elapsed time use unsigned differences and account for counter wrap. A notification may cover several periods.

SOUND INFO writes the available backend and ports to an OUT buffer. WRITE consumes the IN buffer's target/value pairs in order and RESET requests hardware initialization. A direct holder uses the reported capabilities to choose PSG output or the DAC. Releasing exclusive ownership invokes device reset. A batch refusal after output and the player's own cached register values have separate consequences. See [audio sessions](snd-sdk.md) for foreground and tick ownership.

#### Timer notifications and real-time sample deadlines

The TIMER service reports elapsed time through a stable interpretation of the CTC counter and its accumulated ticks. Reading a down-counter independently of the associated tick count would be ambiguous if the counter wrapped between observations; the service uses a consistent observation before reporting NOW. A subscriber can request notifications, but a delivered event can represent multiple elapsed periods. A program that advances animation or musical time should distinguish elapsed time from the count of callback invocations.

SOUND has a different need: it must communicate register updates to a finite set of physical sound sources, often at regular musical ticks. The provider handles capabilities, ownership and reset, while the sound SDK interprets songs or manual notes. A batch amortizes service overhead and preserves the ordering of output operations. Direct output is available to an exclusive holder where its capabilities permit it. PCM sample output has tighter deadlines than deferred events can provide; the IOC real-time clock and common-resident NMI path meet those deadlines without adding a general scheduler. The [audio architecture](snd-sdk.md) explains the buffering and ownership consequences.

### Storage provider

IOC-FAT translates FILE cursor operations and FS namespace requests into controller commands. Cached block and path entries persist across individual calls. A bulk READY authorizes movement of bytes, while a matching write completion establishes the transport result. Provider-level position, short counts and errors are reported back through FILE. See the [filesystem protocol tables](filesystem.md#transfer-semantics).

## Driver state and cache storage

Each driver has a prepared CODE view and a declared set of canonical DATA dependencies. The primary object holds persistent driver state, including the display provider's ownership and interrupt state. The IOCFAT listing memo lives in the extension object and requires the second DATA view. Both objects can remain active while a nested call selects another CODE group. The transport can return a pointer into its canonical DATA object. Its bytes remain usable while that object is visible and the transport has not reused the reply buffer.

IOCFAT owns a cache extent of 32 × 512-byte blocks and 8 × 128-byte path records, reached through preserving block copies. The foreground application owns glyph and expansion storage. [Memory](memory.md) describes DAT apertures and the private copy stack.

## Initialization, dispatch and release

Reset gives the driver objects their linked backing. The recovery loader installs [binding metadata](module-format.md) and invokes initialization. Foreground calls prepare all required DATA before they publish a call owner or enter CODE. The outer call uses the fixed driver stack. Nested calls keep the active stack and restore the predecessor mappings when they return. Calls on a driver-private DATA stack may reuse required DATA that is already mapped. Admission refuses any required DATA change while that stack is live.

An IRQ forces its own prepared handler mapping on the ISR stack. It restores the interrupted map and mirror state without consuming foreground activation records. NMI keeps the interrupted mappings. Applications continue to bind typed endpoints and make synchronous channel calls.

### Taking over a shared peripheral

Exclusive binding is useful when a sequence of operations must be performed without a second client changing the device state. VIDEO, SOUND and SERIAL are examples. The normal provider interface remains the place to acquire ownership and negotiate the direct access information; a raw port address alone does not establish a session.

For example, a picture viewer acquires VIDEO, selects its mode and uploads pixels directly. The console no longer controls the display while the viewer is using it. On exit the handle release gives the VIDEO driver an opportunity to restore a blank hardware baseline. A sound player similarly acquires SOUND, sets up the output state and releases it when finished, allowing the provider to reset the hardware. A direct serial holder needs exclusive access because a rescue polling path consuming input concurrently could destroy its receive protocol.

Process-owned handles make these operations part of ordinary process teardown. This is useful when a child exits with an outstanding device claim, but release is not a transaction that undoes every byte sent to hardware. Clients should finish their own pending operations, stop any active producer or clock that depends on them, and handle errors before relinquishing ownership.

## Restrictions during dispatch

Driver-reachable nucleus code/data stays fixed/common. Driver private stacks obey the residency policy's remap checks. A single active borrow must be retired before unrelated remaps. NMI code does not remap or depend on these foreground windows.

These constraints have different checks and consequences. [`mapcheck.py`](../tools/mapcheck.py) checks driver-reachable nucleus residency and declared private-stack placement against the [residency policy](../config/residency.json). It does not prove every runtime pointer or stack use safe: replacing the page that holds live code, data or a stack can make execution use unrelated bytes rather than return an error.

The [native borrow service](../kernel/ipc/ipc_call.asm) refuses to replace an outer request's loan. Only the owning request may replace or release its loan, and release runs in foreground provider context. Stop using the address as soon as the loan ends. NMI handlers must preserve the foreground mapping throughout a transition.

Direct port users retain a live exclusive handle and obey the reported backend/port capabilities. VDP command completion and two-byte port sequences have distinct wait/IFF contracts; a submitted command is not necessarily complete. Sound batches can partially OUT before refusal. Timer deadline comparisons rely on half-range arithmetic and sufficiently frequent observations.

## Device and transport failures

A call can fail after provider output; carried structural refusals and negative signed results differ. Borrow release checks the active request depth. Its foreground precondition keeps an IRQ from altering the interrupted request's loan. Driver boot or init failure can retain pages/metadata and is fatal for required drivers.

Limits that callers must account for include 16-bit driver-span addition wrap, IOC pre-copy staging bounds that remain caller obligations, IOCFAT seek overflow, timer half-range assumptions and HID initialization that latches availability failure. [Audio](snd-sdk.md) and [graphics](gfx-sdk.md) describe further direct-path cleanup/partial-effect limits.

## Driver budgets

Prepared CODE groups, canonical state and dedicated cache pages have [linked capacity limits](memory.md#linked-budgets). Request slots, nesting, staging and provider caches have their own limits. Accepted timing evidence applies only to its named path/configuration. MAME and source review do not prove peripheral wiring, real IRQ/NMI timing or analog output.

## Implementation locator

[Channel call and copies](../kernel/ipc/ipc_call.asm) · [Bulk, borrow and setup](../kernel/ipc/ipc.c) · [IRQ shim](../kernel/ipc/ipc_asm.asm) · [Loader](../kernel/driver/driver_loader.c) · [Driver API](../drivers/include/driver.h) · [IOC](../drivers/ioc/ioc_proto.c) · [HID](../drivers/hid/hid.c) · [VIDEO](../drivers/v9958/v9958_proto.c) · [Foreground terminal](../user/sdk/con/terminal.c) · [IOCFAT](../drivers/iocfat/iocfat.c) · [TIMER](../drivers/timer/timer_proto.c) · [SOUND](../drivers/sound/sound_proto.c) · [SIO](../drivers/sio/sio_proto.c) · [JOY](../drivers/joy/joy_io.asm)

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [Driver images](module-format.md) · [VFS](vfs.md) · [Graphics](gfx-sdk.md) · [Audio](snd-sdk.md) · [TUI](tui-sdk.md)
