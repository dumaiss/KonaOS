# Devices, IPC and hardware ownership

## Resident providers

This explains persistent driver responsibilities, synchronous IPC and device ownership. [Driver callbacks](../drivers/include/driver.h), [protocol operations](../abi/kos/protocol.h) and specialized ABI headers own exact declarations/records. [MOD](module-format.md) owns image bytes/lifecycle; [driver manifests](../drivers/manifests.md) own selected publications/dependencies.

## Calling into the domain

The nucleus routes typed process handles to endpoints/object ids. Driver code executes with native physical domain pages mapped at system entries 3–6, with fixed/common callbacks still available. Descriptor copies resolve the captured current caller map. Exclusive device handles authorize direct SDK port paths; they do not assign a fixed physical bank.

## Published devices

| Driver/publication | Responsibility |
|---|---|
| SIO `/dev/serial/0` | Serial protocol, bounded I/O and exclusive direct-port ownership |
| IOC `/dev/ioc`, `/dev/rtclock` | Controller command/reply transport, bulk transfers and RT-clock ownership |
| HID `/dev/input/keyboard`, `/dev/input/mouse` | IOC-backed keyboard/mouse reports |
| V9958 `/dev/video` | VIDEO protocol, direct-info/exclusive graphics and console restoration |
| CONSOLE `/dev/console` | Configured video+HID+serial composition or serial variant; semantic RENDER/byte stream |
| IOC-FAT `/fs` | FILE/DIR/metadata and block/path caches over IOC |
| TIMER `/dev/timer` | Counter/rate/event subscriptions over CTC |
| SOUND `/dev/sound` | SN76489/AY/DAC capabilities, direct information, batches and release/reset |
| JOY `/dev/input/joy/0`, `/1` | Controller port sampling |

Production selects the video/HID console in [its system description](../systems/production.json). Dependency selection is a build choice; required-driver failure is not runtime fallback.

## Descriptors, copies and borrowing

The [IPC ABI](../abi/kos/ipc.h) owns the 32-byte frame, directions and signed result channels. A descriptor captures a bounded caller buffer for one synchronous invocation; callbacks validate live id/direction/offset/driver-side extent before copying. Nucleus staging capacity is an additional caller obligation.

Borrow lends an eligible caller page-zero span without copying, writes required length output only on success, and expires when its owning dispatch returns. Explicit release ends it earlier before conflicting remaps/lifetimes; dispatch cleanup invalidates the returning depth automatically. Bulk callbacks access the calling endpoint's assigned extent. Bulk-map temporarily lends driver page zero; no descriptor/raw pointer persists beyond its span.

Nonreentrant active endpoints refuse recursion unless declared reentrant. Nested calls have a four-level limit. IRQ callbacks and event posting have separate restrictions; foreground open spans prohibit operations whose remaps would invalidate them.

## Device operations

In these tables, descriptor directions refer to the caller. IN supplies bytes to a service and OUT receives them. Small inline results travel in the reply frame.

### Serial console and direct serial

SIO bounds its waits. A timeout after a prefix can produce a short count. INFO supplies the data and control ports individually. While a direct holder owns the channel, even rescue-console polling must leave the ports alone. Releasing a direct hold reapplies channel setup and drains the receive FIFO.

| op | number | frame | result |
|---|---|---|---|
| `KSIO_OP_PUTC` | 0 | `arg0` = byte | 0 or `-KOS_ETIMEDOUT` |
| `KSIO_OP_WRITE` | 1 | desc in, offset, length | bytes written |
| `KSIO_OP_POLL` | 2 | — | 1 when a byte is pending, else 0 |
| `KSIO_OP_GETC` | 3 | — | byte 0-255, or `-KOS_EAGAIN` |
| `KSIO_OP_READ` | 4 | desc out, offset, length | bytes drained |
| `KSIO_OP_INFO` | 5 | — | 0; `payload[0]` the flags (`KSIO_CAP_DIRECT_IO`), `[1]` the data port, `[2]` the control port, `[3..6]` the baud rate little-endian |

### IOC command and bulk lanes

A command reply can admit one bulk phase only when the request class supports it and the READY record supplies a valid direction, transfer id and length (1–512 bytes). An ordinary reply of the same size leaves the lane idle. The driver refuses competing operations until the admitted phase finishes. A bulk write needs a successful DONE with the matching transfer id. On malformed replies, mismatched completion or timeout, the driver releases the lane and clears admission. Link recovery precedes the next command. A successful transport exchange can still carry a controller refusal.

| op | number | frame | result |
|---|---|---|---|
| `KIOC_OP_COMMAND` | 0 | `arg0` request type, `arg1` DATA length (0-24), `payload` DATA | 0; reply: `arg0` type, `arg1` DATA length, `payload[0..1]` reply-frame address, `payload[2]` STATUS |
| `KIOC_OP_REPLY` | 1 | desc out, offset, length | bytes copied from the stored reply |
| `KIOC_OP_BULK_READ` | 2 | `arg1` length (1-512); desc out, or `payload[0..1]` a hot-tier buffer of the caller's | the length |
| `KIOC_OP_BULK_WRITE` | 3 | `arg1` length (1-512); desc in, or `payload[0..1]` a hot-tier buffer of the caller's | the length |
| `KIOC_OP_STATUS` | 4 | — | the semantic status word (`KIOC_STATUS_*`) |
| `KIOC_OP_READY` | 5 | — | 1 when the link is up and no recovery is pending |
| `KIOC_OP_COMMAND_READ` | 6 | as `KIOC_OP_COMMAND` with DATA 0-20, `payload[20..21]` the capacity, `payload[22..23]` the buffer: a hot-tier buffer of the caller's, or inside the live lend (`borrowed`) | the bulk length, 0 when the reply admitted no bulk phase; the READY is refused (`-KOS_EINVAL`, the link recovers before the next command) unless it admits at most the capacity into that buffer and echoes the request's DATA 2-5 (the FS2 offset) at its DATA 4-7, all checked before the first payload byte is stored |
| `KIOC_OP_RT_CLOCK` | 7 | `arg1` rate in Hz, 0 stops | 0; `-KOS_EINVAL` without the `/dev/rtclock` hold or for a rate the controller refuses, `-KOS_ENOTSUP` for firmware without the RT clock |

### Keyboard

The keyboard ring buffers bytes, including control and VT100 sequences. The driver first serves available bytes. When the controller signals pending input, it requests only what it has room to retain because the controller dequeues the bytes it sends. An empty or failed fetch backs off so a dead link cannot monopolize console polling.

| op | number | frame | result |
|---|---|---|---|
| `KHID_OP_READ_TEXT` | 0 | desc out, offset, maximum | bytes transferred (0 when empty) |
| `KHID_OP_POLL` | 1 | — | 1 when a byte is buffered |
| `KHID_OP_GETC` | 2 | — | byte, or `-KOS_EAGAIN` |
| `KHID_OP_READY` | 3 | — | 1 when the IOC link is up |

### Mouse

Motion is relative. Each successful report consumes accumulated controller motion and includes held buttons and press edges. The application or SDK tracks position, scaling and clipping. Keyboard buffering and mouse backoff have independent state.

| op | number | frame | result |
|---|---|---|---|
| `KMOUSE_OP_READ` | 0 | — | 0, the 9-byte report in the reply payload |

### V9958 terminal and direct graphics

Terminal clients can send bytes or validated semantic rendering records. Direct graphics clients acquire exclusive VIDEO, read backend information and select their own mode. Terminal, VRAM and sprite state can all have changed when the holder releases the display. The provider owns restoration.

| op | number | frame | result |
|---|---|---|---|
| `KVIDEO_OP_SEND` | 0 | `arg0` = native operation; desc in, offset, length for the streaming ones | 0 or negative |
| `KVIDEO_OP_WRITE` | 1 | desc in, offset, length: bytes for the terminal | bytes consumed |
| `KVIDEO_OP_PUTC` | 2 | `arg0` = byte | 0 |
| `KVIDEO_OP_RESET` | 3 | — | 0, or `-KOS_ENODEV` |
| `KVIDEO_OP_RENDER` | 4 | desc in: one validated console render stream | bytes consumed |
| `KVIDEO_OP_INFO` | 5 | — | 0 |
| `KVIDEO_OP_DIRECT_INFO` | 6 | —, only to the exclusive holder | 0, or `-KOS_EBUSY` |

### Console composition

The configured console combines its output and input dependencies. The console can forward a descriptor down a nested call. INFO reports the grid and supported rendering capabilities. Test these capabilities before choosing a rendering path. A serial client can receive ANSI bytes even though it cannot execute a semantic cell-render stream.

| op | number | frame | result |
|---|---|---|---|
| `KCONSOLE_OP_WRITE` | 0 | desc in, offset, length | bytes written |
| `KCONSOLE_OP_READ` | 1 | desc out, offset, length | bytes pending, without waiting |
| `KCONSOLE_OP_GETC` | 2 | — | byte, or `-KOS_EAGAIN` |
| `KCONSOLE_OP_POLL` | 3 | — | 1 when input is pending |
| `KCONSOLE_OP_PUTC` | 4 | `arg0` = byte | 1, or negative |
| `KCONSOLE_OP_RESET` | 5 | — | 0 |
| `KCONSOLE_OP_RENDER` | 6 | desc in, offset, length: one `kos/console_render.h` stream | bytes consumed, or `-KOS_ENOTSUP` |
| `KCONSOLE_OP_INFO` | 7 | — | 0; the reply payload is `struct kconsole_info` |

### Controller ports, timers and sound

JOY publishes two objects served by one endpoint. READ samples the selected controller's active-low byte. The SDK decodes directions, buttons or keypad states; an idle byte can also indicate an absent pad.

The CTC timer exposes NOW (0), INFO (1) and EVENT (2). NOW combines a tick count and down-counter, retrying if a tick changed between readings. INFO supplies the units needed for conversion. EVENT programs a subscribed event period, with zero stopping it. Applications that need elapsed time use unsigned differences and account for counter wrap. A notification may cover several periods.

SOUND INFO describes the available backend and ports. WRITE consumes target/value pairs in order and RESET requests hardware initialization. A direct holder uses the reported capabilities to choose PSG output or the DAC. Releasing exclusive ownership invokes device reset. A batch refusal after output and the player's own cached register values have separate consequences. See [audio sessions](snd-sdk.md) for foreground and tick ownership.

### Storage provider

IOC-FAT translates FILE cursor operations and FS namespace requests into controller commands. Cached block and path entries persist across individual calls. A bulk READY authorizes movement of bytes, while a matching write completion establishes the transport result. Provider-level position, short counts and errors are reported back through FILE. See the [filesystem protocol tables](filesystem.md#transfer-semantics).

## Domain and cache storage

The shared domain holds up to seven physical pages, with persistent hot/I/O data and lower boot/bulk/mapped roles. Call frames retain endpoint owner, caller identity and descriptor data. Outermost calls use the fixed driver stack; nested calls retain the appropriate driver context/stack. Driver-side copies can use a nucleus fixed copy stack while system windows change.

IOCFAT bulk cache is 32 × 512-byte blocks plus 8 × 128-byte path records. V9958 mapped font/cache data is driver-owned; CONSOLE/TUI/graphics each maintain separate logical/physical state. Holding exclusive VIDEO/SOUND/SERIAL changes ownership, not the lifetime of arbitrary application buffers.

## Initialization, dispatch and release

Boot copies/zeros admitted module roles, installs endpoint/publication metadata and invokes boot/init. At runtime a process binds a typed object, sends a synchronous frame and optional buffer descriptor, then receives signed protocol status/output. The shim maps the domain and restores prior mappings/stack on return.

Exclusive bind checks conflicts and provider capability; release notifications let a driver restore its console/serial/sound policy. Process teardown performs the same local handle release path. IRQ trampolines preserve interrupted mapping and invoke installed domain handlers without using foreground copy windows. TIMER events accumulate counts for deferred process delivery.

## Restrictions during dispatch

Driver-reachable nucleus code/data stays fixed/common. Driver private stacks obey the residency policy's remap checks. Borrow/bulk-map ownership is singleton and must be retired before unrelated remaps. NMI code does not remap or depend on these foreground windows.

Direct port users retain a live exclusive handle and obey the reported backend/port capabilities. VDP command completion and two-byte port sequences have distinct wait/IFF contracts; a submitted command is not necessarily complete. Sound batches can partially OUT before refusal. Timer deadline comparisons rely on half-range arithmetic and sufficiently frequent observations.

## Device and transport failures

IPC can fail after provider output; carried structural errors and negative signed results differ. Borrow-release and IRQ-release helpers do not universally revalidate owner identity. Domain boot/init failure can retain pages/metadata and is fatal for required drivers.

Limits that callers must account for include 16-bit driver-span addition wrap, IOC pre-copy staging bounds that remain caller obligations, IOCFAT seek overflow, timer half-range assumptions and HID initialization that latches availability failure. [Audio](snd-sdk.md) and [graphics](gfx-sdk.md) describe further direct-path cleanup/partial-effect limits.

## Driver budgets

Tier capacities are [memory constraints](memory.md#linked-budgets); descriptor, nesting, staging and provider caches are separate limits. Accepted timing evidence applies only to its named path/configuration. MAME and source review do not prove peripheral wiring, real IRQ/NMI timing or analog output.

## Implementation locator

[IPC](../kernel/ipc/ipc.c) · [Call/IRQ shim](../kernel/ipc/ipc_asm.asm) · [Loader](../kernel/driver/driver_loader.c) · [Driver API](../drivers/include/driver.h) · [IOC](../drivers/ioc/ioc_proto.c) · [HID](../drivers/hid/hid.c) · [VIDEO](../drivers/v9958/v9958_proto.c) · [CONSOLE](../drivers/console/console_proto.c) · [IOCFAT](../drivers/iocfat/iocfat.c) · [TIMER](../drivers/timer/timer_proto.c) · [SOUND](../drivers/sound/sound_proto.c) · [SIO](../drivers/sio/sio_proto.c) · [JOY](../drivers/joy/joy_io.asm)

## Further reading

[Architecture](architecture.md) · [Memory](memory.md) · [Driver images](module-format.md) · [VFS](vfs.md) · [Graphics](gfx-sdk.md) · [Audio](snd-sdk.md) · [TUI](tui-sdk.md)
