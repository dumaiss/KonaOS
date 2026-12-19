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
| V9958 `/dev/video` | VIDEO protocol, direct-info/exclusive graphics and console restoration | — |
| CONSOLE `/dev/console` | Configured video+HID+serial composition or serial variant; semantic RENDER/byte stream | VIDEO (V9958), INPUT (HID), SERIAL (SIO); serial variant: SERIAL only |
| IOC-FAT `/fs` | FILE/DIR/metadata and block/path caches over IOC | IOC |
| TIMER `/dev/timer` | Counter/rate/event subscriptions over CTC | — |
| SOUND `/dev/sound` | SN76489/AY/DAC capabilities, direct information, batches and release/reset | — |
| JOY `/dev/input/joy/0`, `/1` | Controller port sampling | — |

Production selects the video/HID console in [its system description](../systems/production.json). The dependencies above are endpoint classes resolved from the selected [driver manifests](../drivers/manifests.md); “—” means no dependency on another driver, not no hardware requirement. Dependency selection is a build choice; required-driver failure is not runtime fallback.

## Request tokens, copies and borrowing

The [channel-call ABI](../abi/kos/ipc.h) owns the buffer word, directions and the two result channels; the [driver interface](../drivers/include/driver.h) owns the handler registers and the services below. A call captures at most one bounded caller buffer for one synchronous request. The handler names it only by the request token in IX, and every service checks the token, direction, offset and length against the capture before it touches a byte.

`kos_copy_in` and `kos_copy_out` move bytes between the buffer and provider memory through one borrowed data window per caller page. `kos_bulk_copy_out` delivers bytes from the driver's cache extent straight into an OUT buffer. `kos_borrow` maps the caller page holding part of the buffer into the DATA window the endpoint does not declare and returns its window address, clamped to that page. An address remains usable until this request replaces or releases its loan, or returns. The bulk callbacks in the `driver_api` table move bytes between the driver's own cache extent and its hot memory, and `bulk_map` maps its font extent at system entry 0 until `bulk_unmap`, which the driver must call before it returns.

Nonreentrant active endpoints refuse recursion unless declared reentrant. Nested calls have a four-level limit. The copy services and `kos_ipc_call` return `EBUSY` in an IRQ handler. `kos_borrow` returns NULL there, and `kos_borrow_release` is a foreground-only operation. An active font span also prevents bulk copies and new loans. Token values may be reused when another request enters the same slot. Retain a token only while its request is live.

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

Borrowing changes the mapping, not ownership. The caller still owns the physical page; the driver holds only a temporary right to access a bounded span during dispatch. Mapping a driver's font extent at entry 0 is a related mechanism for the driver's own storage. End a loan or font span before an incompatible remap. A valid new loan can replace this request’s existing loan. An inner request cannot replace an outer loan. Retirement clears the retiring request's loan and restores entry 0 if it left a font span open. A nested return preserves an outer request's span.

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

The command and bulk loops also coexist with asynchronous hardware activity. Some port sequences must be protected from maskable IRQ interference, but NMI is not disabled by DI. The real-time clock and transport therefore have an explicit coexistence requirement; timing-sensitive data movement must respect the real-time path rather than assume that disabling maskable interrupts makes every interval uninterrupted. See the [audio chapter](snd-sdk.md) for the foreground and NMI split.

### Keyboard

The keyboard ring buffers bytes, including control and VT100 sequences. The driver first serves available bytes. When the controller signals pending input, it requests only what it has room to retain because the controller dequeues the bytes it sends. An empty or failed fetch backs off so a dead link cannot monopolize console polling.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KHID_OP_READ_TEXT` | 0 | OUT buffer, its length the maximum | bytes transferred (0 when empty) |
| `KHID_OP_POLL` | 1 | — | 1 when a byte is buffered |
| `KHID_OP_GETC` | 2 | — | byte, or `-KOS_EAGAIN` |
| `KHID_OP_READY` | 3 | — | 1 when the IOC link is up |

#### Input buffering and polling policy

Input arrives independently of the process that eventually consumes it. The keyboard driver's ring decouples controller fetches from individual application reads, so an interactive client can poll or ask for a bounded string without requiring a new controller exchange for every byte. Because a controller fetch consumes input, the driver's available ring capacity constrains the request. Fetching more than the available space would lose bytes before a caller could read them.

A lack of input is ordinary, not exceptional. A busy polling application also needs bounded behavior when a controller is absent or the link is degraded. Backoff separates the absence of useful input from continuously repeating an expensive failed transaction. The console and direct input clients use the same typed service vocabulary rather than each interpreting the transport's signaling independently.

### Mouse

Motion is relative. Each successful report consumes accumulated controller motion and includes held buttons and press edges. The application or SDK tracks position, scaling and clipping. Keyboard buffering and mouse backoff have independent state.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KMOUSE_OP_READ` | 0 | OUT buffer of at least 9 bytes | 0, the 9-byte report in the buffer |

### V9958 terminal and direct graphics

Terminal clients can send bytes or validated semantic rendering records. Direct graphics clients acquire exclusive VIDEO, read backend information and select their own mode. Terminal, VRAM and sprite state can all have changed when the holder releases the display. The provider owns restoration.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KVIDEO_OP_SEND` | 0 | E = the VIDEO operation; IN buffer for the five streaming ones | 0 or negative |
| `KVIDEO_OP_WRITE` | 1 | IN buffer: bytes for the terminal | bytes consumed |
| `KVIDEO_OP_PUTC` | 2 | E = byte | 0 |
| `KVIDEO_OP_RESET` | 3 | — | 0, or `-KOS_ENODEV` |
| `KVIDEO_OP_RENDER` | 4 | IN buffer: one validated console render stream | bytes consumed |
| `KVIDEO_OP_INFO` | 5 | OUT buffer: the terminal's `struct kconsole_info` | 0 |
| `KVIDEO_OP_DIRECT_INFO` | 6 | OUT buffer: a `struct kvideo_direct_info`; only to the exclusive holder | 0, or `-KOS_EBUSY` |
| `KVIDEO_OP_POINTER` | 7 | HL = x (0-509), DE = y (0-207); HL = `KVIDEO_POINTER_HIDE` hides | 0 |

#### A terminal implemented on graphics hardware

The terminal is not a hardware character generator exposed directly to applications. It uses the V9958 bitmap and command facilities to present a character-cell interface. Character bytes are interpreted as printable glyphs or controls, and the renderer turns cells into packed VRAM pixels. A six-pixel-wide glyph in the 512-column four-bit mode occupies three whole bytes per scanline. Font and expansion data can therefore generate the cell's packed bytes without reading neighbouring pixels back from VRAM. Runs of glyphs amortize video-address setup across several cells.

Scrolling is a particularly important example of hardware-aware policy. Instead of copying every visible row upward whenever a line is added, a circular bitmap can change the display origin. The renderer clears newly exposed rows and uses the VDP for the areas that must retain their position. Logical terminal coordinates and the physical scanline at which a cell resides are consequently distinct. Cursor and pointer placement must account for the origin; sprites allow those indicators to be moved without reconstructing all the pixels beneath them.

The semantic rendering protocol is designed for applications that already have a logical cell surface. Such a client can express changed text, inversion or scrolling rather than reconstructing the operation as a long series of escape sequences and characters. The driver validates the rendering description before consuming it and can synchronize the physical update at a transaction boundary. A client should still test capabilities before using these operations: an ANSI serial stream and a V9958 cell renderer have different execution costs and abilities.

Exclusive graphics changes who may configure the hardware. During a direct graphics session, normal terminal output must not reprogram the VDP behind the holder's back. Release is more than clearing a handle bit: the driver may have to reestablish the console's display mode, terminal, palette and sprite state. The application-facing rendering model and its own VRAM layout are described in [libgfx](gfx-sdk.md).

### Console composition

The configured console combines its output and input dependencies. It forwards each operation whole to the selected driver: the registers unchanged and the caller's buffer as a forward of its own request. INFO reports the grid and supported rendering capabilities. Test these capabilities before choosing a rendering path. A serial client can receive ANSI bytes even though it cannot execute a semantic cell-render stream.

| op | number | registers and buffer | result |
|---|---|---|---|
| `KCONSOLE_OP_WRITE` | 0 | IN buffer | bytes written |
| `KCONSOLE_OP_READ` | 1 | OUT buffer | bytes pending, without waiting |
| `KCONSOLE_OP_GETC` | 2 | — | byte, or `-KOS_EAGAIN` |
| `KCONSOLE_OP_POLL` | 3 | — | 1 when input is pending |
| `KCONSOLE_OP_PUTC` | 4 | E = byte | 1, or negative |
| `KCONSOLE_OP_RESET` | 5 | — | 0 |
| `KCONSOLE_OP_RENDER` | 6 | IN buffer: one `kos/console_render.h` stream | bytes consumed, or `-KOS_ENOTSUP` |
| `KCONSOLE_OP_INFO` | 7 | OUT buffer of at least `KCONSOLE_INFO_SIZE` bytes | 0; the buffer holds `struct kconsole_info` |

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

Each driver has a prepared CODE view and a declared set of canonical DATA dependencies. The primary object holds persistent driver state, including the display renderer's private stack and console state. The IOCFAT listing memo lives in the extension object and requires the second DATA view. Both objects can remain active while a nested call selects another CODE group. The transport can return a pointer into its canonical DATA object. Its bytes remain usable while that object is visible and the transport has not reused the reply buffer.

IOCFAT owns a cache extent of 32 × 512-byte blocks and 8 × 128-byte path records, reached through preserving block copies. The display owns a distinct low extent containing the font and expansion tables. The page-zero span maps this object only during the operation that owns it. The low image includes the common NMI jump. [Memory](memory.md) describes DAT apertures and the private copy stack.

## Initialization, dispatch and release

Reset gives the driver objects their linked backing. The recovery loader installs [binding metadata](module-format.md) and invokes initialization. Foreground calls prepare all required DATA before they publish a call owner or enter CODE. The outer call uses the fixed driver stack. Nested calls keep the active stack and restore the predecessor mappings when they return. Calls on a driver-private DATA stack may reuse required DATA that is already mapped. Admission refuses any required DATA change while that stack is live.

An IRQ forces its own prepared handler mapping on the ISR stack. It restores the interrupted map and mirror state without consuming foreground activation records. NMI keeps the interrupted mappings. Applications continue to bind typed endpoints and make synchronous channel calls.

### Taking over a shared peripheral

Exclusive binding is useful when a sequence of operations must be performed without a second client changing the device state. VIDEO, SOUND and SERIAL are examples. The normal provider interface remains the place to acquire ownership and negotiate the direct access information; a raw port address alone does not establish a session.

For example, a picture viewer acquires VIDEO, selects its mode and uploads pixels directly. The console no longer controls the display while the viewer is using it. On exit the handle release gives the VIDEO driver an opportunity to restore the console. A sound player similarly acquires SOUND, sets up the output state and releases it when finished, allowing the provider to reset the hardware. A direct serial holder needs exclusive access because a rescue polling path consuming input concurrently could destroy its receive protocol.

Process-owned handles make these operations part of ordinary process teardown. This is useful when a child exits with an outstanding device claim, but release is not a transaction that undoes every byte sent to hardware. Clients should finish their own pending operations, stop any active producer or clock that depends on them, and handle errors before relinquishing ownership.

## Restrictions during dispatch

Driver-reachable nucleus code/data stays fixed/common. Driver private stacks obey the residency policy's remap checks. A borrow and a font span are each singletons and must be retired before unrelated remaps. NMI code does not remap or depend on these foreground windows.

These constraints have different checks and consequences. [`mapcheck.py`](../tools/mapcheck.py) checks driver-reachable nucleus residency and declared private-stack placement against the [residency policy](../config/residency.json). It does not prove every runtime pointer or stack use safe: replacing the page that holds live code, data or a stack can make execution use unrelated bytes rather than return an error.

The [bulk and font-span services](../kernel/ipc/ipc.c) refuse a second font span with `EBUSY` and hold bulk copies until the font span closes. The [native borrow service](../kernel/ipc/ipc_call.asm) refuses an active font span or an outer request's loan. Only the owning request may replace or release its loan, and release runs in foreground provider context. Stop using the address as soon as the loan ends. NMI handlers must preserve the foreground mapping throughout a transition.

Direct port users retain a live exclusive handle and obey the reported backend/port capabilities. VDP command completion and two-byte port sequences have distinct wait/IFF contracts; a submitted command is not necessarily complete. Sound batches can partially OUT before refusal. Timer deadline comparisons rely on half-range arithmetic and sufficiently frequent observations.

## Device and transport failures

A call can fail after provider output; carried structural refusals and negative signed results differ. Borrow release checks the active request depth. Its foreground precondition keeps an IRQ from altering the interrupted request's loan. Driver boot or init failure can retain pages/metadata and is fatal for required drivers.

Limits that callers must account for include 16-bit driver-span addition wrap, IOC pre-copy staging bounds that remain caller obligations, IOCFAT seek overflow, timer half-range assumptions and HID initialization that latches availability failure. [Audio](snd-sdk.md) and [graphics](gfx-sdk.md) describe further direct-path cleanup/partial-effect limits.

## Driver budgets

Prepared CODE groups, canonical state and dedicated font and cache pages have [linked capacity limits](memory.md#linked-budgets). Request slots, nesting, staging and provider caches have their own limits. Accepted timing evidence applies only to its named path/configuration. MAME and source review do not prove peripheral wiring, real IRQ/NMI timing or analog output.

## Implementation locator

[Channel call and copies](../kernel/ipc/ipc_call.asm) · [Bulk, borrow and setup](../kernel/ipc/ipc.c) · [IRQ shim](../kernel/ipc/ipc_asm.asm) · [Loader](../kernel/driver/driver_loader.c) · [Driver API](../drivers/include/driver.h) · [IOC](../drivers/ioc/ioc_proto.c) · [HID](../drivers/hid/hid.c) · [VIDEO](../drivers/v9958/v9958_proto.c) · [CONSOLE](../drivers/console/console_proto.c) · [IOCFAT](../drivers/iocfat/iocfat.c) · [TIMER](../drivers/timer/timer_proto.c) · [SOUND](../drivers/sound/sound_proto.c) · [SIO](../drivers/sio/sio_proto.c) · [JOY](../drivers/joy/joy_io.asm)

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [Driver images](module-format.md) · [VFS](vfs.md) · [Graphics](gfx-sdk.md) · [Audio](snd-sdk.md) · [TUI](tui-sdk.md)
