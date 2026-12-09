# 5 | Building and placing a program

The Make declaration describes the executable you intend to run. A source list alone cannot express it. The placer needs to know which modules can disappear, which functions are reached indirectly, how much room the stack requires and which logical addresses the EXE will reserve. A link map tells you how much code you bought. The placement report tells you where and under what conditions you can call it.

### The program rule

`exe_program` takes a target name, source directory, source list and optional settings. Source filenames are relative to the declared directory. C goes through SDCC and assembly through sdasz80. Link optional libraries in dependency order, before libkos. For a form use `LIBS=tui_widgets:tui`. For a player that reads a KRES entry use `LIBS=snd:kres`. Add `INCLUDES` for application-owned headers. Include `kos.h` followed by the optional public SDK headers your sources need. The rule supplies the ordering that lets wrappers reach the underlying ABI declarations. Duplicating private include paths can select a similarly named header with a very different purpose.

The standalone kit supplies startup and archives in its `lib` directory. The program rule selects archive **members** that satisfy actual references. A new reference can bring its member, its callees and its static data. A status print can therefore alter permanent-code size enough to change a placement decision. Compare the placement report before and after enabling a feature. Counting the bytes in the source change gives little indication of the linked cost.

| Setting | Default or form | Use |
| --- | --- | --- |
| `STACK`, `STACK_TOP` | 256 bytes, exclusive top E000h | Reserve permanent stack, including nested calls and handler work |
| `HEADROOM` | 64 bytes | Leave slack in permanent placement |
| `SCRATCH`, `LOWBASE` | `kos_scratch:16`, 0100h | Identify gate-visible workspace for the image |
| `CODEBASE`, `ENTRY` | 015Dh, `kos_entry` | Set the linked code origin and entry symbol |
| `NO_CRT0=1` | Custom entry | Replace SDK startup deliberately |
| `ZONES`, `OVERLAYS`, `DATASEGS` | Named logical runs and bindings | Declare storage geometry to both placer and loader |
| `BLOBS` | Colon-separated payload files | Include unbound DATA objects |
| `PLACE`, `PERMANENT`, `PRIVATE` | Module or source placement | Pin a member, preserve a closure or keep private data in its CODE segment |
| `TUI_GRID` | 85x26 or 128x35 | Select the linked TUI archive capacity |
| `STAGE=1` | Copy packed EXE into modules directory | Stage inputs for an image build |

### Read the build products in order

Under `build/user/NAME`, the map locates symbols. The `place/placement.txt` report accounts for permanent runs, selected members, stack and segmented allocations. Generated `zones.h` supplies names for zone IDs, bases, sizes, uses and segment IDs. The manifest connects the linked layout to the packer. The final EXE and its validation report identify what will go on the card. Save the diagnostic from the *first* rejected stage. Later error messages can merely report that a file from that stage is missing.

The tools can discover many direct calls and data references from relocations. They cannot infer an arbitrary relationship between an integer, a table slot and a C function reached later. The program rule supplies pointer-member declarations for library callback tables. Review these whenever changing the contents or placement of such a table. An invisible edge can work for weeks in the home map and fail on the first real overlay invocation.

### The C implementation you are targeting

Normal pointers and `int` are 16 bits in the target model. A file offset or a timer count may need 32. Widen an operand *before* a shift or addition that needs the extra range. A cast applied to the final, already truncated value is too late. Take special care when computing `count * sizeof(record)` for namespace results or `size * nmemb` for stdio. Check against the true destination extent before passing a count to the library.

The compact runtime supplies selected memory, string, conversion, formatting and stdio routines. Read `klibc/fmt.h` for conversion signatures and the target formatter’s supported widths. Bound the width as well as the digits and terminator. A number that fits in five characters can still overflow a conversion buffer if a format requests fifty padding positions. Use a byte length for binary objects, including text assets that can contain zero. Use C string operations only where the terminator falls inside accessible storage.

Do not assume all host compiler helpers are available. In particular, an apparently modest calculation involving general 32-bit multiplication may introduce an unresolved runtime helper. Inspect the emitted references. For a sector count with a proven upper bound, a widened shift by nine can compute a 512-byte scale exactly; a sample rate times an arbitrary duration needs a proper overflow and implementation strategy. Choose the arithmetic from the domain and prove its range. Treat an unresolved helper as a toolchain dependency to resolve explicitly.

Writable globals with initializers needing an SDCC initializer copy are unsupported. The packer rejects nonempty initializer areas because startup has no corresponding copy step. Put mutable storage in BSS and establish nonzero defaults in code. Keep immutable lookup tables const and place them with attention to who reads them. A raw assembly entry or a foreign compiler must also match SDCC’s call convention, packed records and startup assumptions at every library boundary.

# 6 | Paths, bindings and service calls

A path selects an object once. A handle remembers what that selection bought. Opening `/fs/MAPS/PORT.BIN` resolves a directory path and establishes a FILE instance with its own position. Reading the next block uses the bound instance. Re-resolving the name for each block would throw away precisely the state that makes a file sequential.

### Walking the namespace

`/system` exposes recovery files in ROM through a read-only provider. `/fs` reaches card storage through IOC-FAT. `/dev` contains published objects and groups. The active system configuration determines which devices are present. A name displayed as a grouping can be enumerable without implementing operations of a leaf. Use `bind` to obtain the resolved type and check it before issuing protocol operations.

Relative names resolve against a canonical per-process CWD. Dot and parent components and separators are normalized before dispatch. Public path input is 1–127 non-NUL bytes, and the canonical path must fit with its terminator in 128 bytes. A component has at most 63 bytes. Namespace enumeration records have a separate 24-byte name field. Do not size a pathname buffer from the field width in an enumeration record. A relative spelling that fits its local input array can still be too long after the CWD prefix is applied.

`list(path, &cookie, entries, capacity)` uses an array of 28-byte namespace records and a caller-owned continuation. Begin with cookie zero, process exactly the returned count and pass the updated cookie into the next call. Use a small capacity whose product with the record size fits the target. Copy any retained name before reusing the array. A zero count ends the traversal. Some providers can turn a late enumeration failure into a short batch or apparent end; a backup utility needs independent evidence that its manifest is complete.

### The synchronous IPC frame

A binding occupies a system row owned by this process and identifies a protocol, endpoint and provider object. `call` takes a narrow binding number and a request record. Keep the full result of `bind` in a signed variable long enough to test for refusal before converting it to the handle type. A negative error narrowed to eight bits can become a plausible-looking handle.

A CALL carries a small value frame and, optionally, a descriptor covering bytes in the active caller map. The nucleus captures the extent and its backing pages for the synchronous crossing. The provider can copy through that description while it executes in a different map. It cannot keep a caller pointer and dereference it later. The caller owns the source or destination through reply. A mapped DATA buffer can therefore participate if its mapping and full extent remain valid for the call.

| Wire item | Size and position | Meaning to the caller |
| --- | --- | --- |
| Frame prefix | 6 bytes at frame offset 0 | Operation, flags, descriptor, arg0 and little-endian arg1 |
| Payload | 24 bytes at offset 6 | Protocol-specific input and output |
| Frame status | Signed 16 bits at offset 30 | Endpoint status for a completed dispatch |
| Enclosing CALL record | 44 bytes, frame at offset 10 | Handle, descriptor extent and direction, frame and separate status at 42 |

@plate call-frame

At RST 30h, carry set reports a structural refusal and A supplies errno. Carry clear returns the primary value in HL. For CALL that value is signed, so a negative provider result remains possible. Testing only carry and then consuming an old payload mistakes an I/O failure for fresh input. The C wrapper translates the crossing according to its own return contract. A short positive file read is successful progress. A failed device write can follow earlier effects at the peripheral.

### Who owns the release?

The process owns the result of a successful bind until unbind or exit. A FILE stream owns its raw binding. A library session usually owns an exclusive device binding. Close the object at the same level that acquired it. Manually unbinding a stream’s handle leaves the stream with stale state. Passing an endpoint ID to `close` or `unbind` substitutes a different kind of identity. Keep different handle kinds in different fields, even when both fit in an `int`.

A release can discard local state before or despite provider cleanup failure. On this SDK a successful local teardown does not establish that the hardware acknowledged a reset or restore. When output must be complete, use the library’s explicit completion operation while the session is still live. Chapter 18 groups failures according to what the caller can still recover.

### Following one call across the map

Consider a FILE read into a DATA view while a decoder is running in a separate CODE zone. Four pieces of information accompany the operation. The handle selects the FILE instance and its position. The request gives a count. The descriptor describes which destination pages back the caller’s addresses. The saved execution state says where to resume, including the active CODE mapping. The provider needs the first three. Only the gate needs the fourth.

If the returned count is 32 for a request of 128, advance the destination by 32 within its admitted span. The next read starts from the file position left by that completed operation. Reopening the file would reset its cursor. Replacing the destination view before accounting for the 32 bytes would make the old pointer unreliable. Save the new logical offset and the actual count before making either change.

# 7 | Files, directories and buffered I/O

Choose a file interface by asking who should control the next byte position. A converter copying blocks needs exact progress and errors. A line-oriented parser benefits from a buffered stream. A media decoder needs an absolute-offset reader whose backing can be a file, a resource or memory. Each choice assigns responsibility for seeking and closing differently.

### Raw FILE operations

`open` accepts `KFS_O_READ`, `KFS_O_WRITE` and the supported create, exclusive and truncate flags. Specify the intended access. An existing file, a directory and a missing name do not admit the same operation. Preserve a negative open result until you have reported it. On success the handle names a provider instance. `read` and `write` return signed byte counts. Advance by the count returned, stop on a negative result, and handle zero progress explicitly. Zero from a nonempty read at EOF is normal. Zero from a nonempty write cannot finish the request.

`seek` takes a signed long offset and SET, CUR or END origin. The SDK returns the resulting position or an error. The wire operation reports status separately and carries the new position in its reply payload. `sync` requests the provider’s flush. `truncate` reduces a writable file to the specified length; a request at or beyond the current length leaves it unchanged. It cannot manufacture a larger file. Shrinking can clamp the current position and invalidate cached blocks.

| Task | Interface | Consequence |
| --- | --- | --- |
| Inspect a path | `stat` | Copy metadata while the output is valid; unknown time has its own representation |
| Create or remove a directory | `mkdir`, `rmdir` | Removal requires an empty directory and a writable provider |
| Delete or rename | `unlink`, `rename` | Provider boundaries matter; inspect refusals such as EROFS and EXDEV |
| List a directory or namespace | `list` with cookie | Enumeration can retain a provider cursor between batches |
| Read recovery data | FILE below `/system` | Per-handle position and EOF above a read-only ROM source |

For a routine that copies into a supplied, permanent buffer, make the exact-read policy explicit. This fragment expects a nonzero valid destination extent of at most 4096 bytes and an open readable file. Its positive partial destination remains the caller’s responsibility after an error.

~~~c
static int read_record(unsigned int file, unsigned char *dst,
                       unsigned int bytes)
{
    unsigned int used = 0;
    while (used < bytes) {
        int n = read(file, dst + used, bytes - used);
        if (n < 0) return n;
        if (n == 0) return -KOS_EIO;
        used += (unsigned int)n;
    }
    return 0;
}
~~~

Here early EOF is an error because the **format** promises a complete record. For a file viewer, the same zero might mean “display the short last page.” Choose the rule before writing the loop.

### The two positions in a stream

`fopen` supports r, w and a byte-stream modes with an optional b suffix. Update modes with a plus are refused. It returns a pointer or NULL, and occupies one of four process-local stream slots. Each slot has a 512-byte buffer. The provider has its own instance limits. IOC-FAT has two file instances across its clients and one directory instance. The global VFS pool holds twelve binding rows shared by processes, including a suspended shell. Running out of any one of these can prevent a new open.

A refill may consume 512 underlying bytes so the parser can consume three. `ftell` describes the stream’s logical position while the provider cursor can already be at the end of the refill. Bypassing the stream to seek the raw handle creates two incompatible accounts of what should come next. On output, the logical position advances as bytes are accepted into memory. They can still be awaiting a provider write.

`fread` and `fwrite` count complete **items**. Use an item size of one when the consumer wants bytes. A partially transferred final item can change some bytes without increasing the reported item count. Inspect `ferror` after a short read and distinguish EOF. `fgets` supplies text subject to capacity and newline handling. Binary file formats need an explicit byte count, including for fields that resemble text.

### Failure after progress

A write-buffer push may have sent a prefix when a later request fails. The stream can retain the batch. An immediate retry or the flush performed by `fclose` can send that prefix again. `fclose` attempts flush, attempts close even after a flush error, clears the stream slot and reports the first relevant failure. After close the old pointer is no longer your recovery mechanism.

For an editor, give the on-disk candidate a separate name. Write and check the payload, flush and close, reopen for content validation, then promote the verified candidate under a provider-appropriate replacement policy. Preserve the earlier file until replacement can be confirmed. A successful count, a provider-level sync and a verified reopen answer three distinct questions. None alone proves behaviour under loss of power.

# 8 | Extended storage and segmented code

Use extended storage when the lifetime of the bytes exceeds the time they need to occupy the working map. A dictionary can stay allocated for the whole process while only a few pages of it are consulted for each lookup. A rarely used importer can keep its executable bytes in a CODE segment while the editor’s normal command loop occupies the home image. Both save logical address space. Only one involves returning to instructions that may have disappeared during the call.

### Runtime objects, loader objects and copies

`xalloc(size, flags)` admits a positive byte count up to 56 KiB in ordinary mode, or up to sixteen 8 KiB pages with `KOS_XMEM_FLAG_UNITS`. Success returns an owned runtime object. `xinfo` reports requested and allocated sizes, using pages for a unit allocation. Set your own logical end. The underlying copy checks can permit access to rounded capacity beyond the content you meant to expose. `xread` and `xwrite` take offsets in an unsigned long with the high byte zero and return counts or errors. Copying a small record often costs less design complexity than maintaining an active view.

Executable DATA and CODE objects belong to the loader and last until process exit. Use `seginfo` with a generated segment ID for kind, object, zone, view and base. `blob(n)` returns the nth unbound DATA object, numbered from one. `xload` is different again. It loads a nonempty file up to 32 KiB into a runtime object that the caller must eventually free. Its convenience cleanup does not propagate every close error. Do not transfer the rules for an xload result to a loader-owned segment.

### A view has three lifetimes

`xview(handle, offset, length, zone, &v)` prepares a descriptor. The returned address and span describe what could be shown. `vopen(&v)` makes it the active mapping for its DATA zone. While it is topmost the pointer addresses the intended bytes. `vclose(&v)` restores its predecessor. `vfree(&v)` releases the prepared identity. On successful release only the ID is cleared; other fields can still look completely convincing. Never use a nonzero pointer field as a liveness test.

@plate views

Suppose a one-page DATA zone begins at 6000h and the first byte you want is at object offset 1FF0h. The first backing page leaves room for sixteen bytes from that offset. A 64-byte request needs a second mapping for the remaining 48. Consume no more than the **returned span**, close the view, move the object offset by confirmed progress and prepare the next range. One extra page of zone width changes the possible span without changing the content’s logical address.

`vreplace` takes the current top and a prepared replacement in the same DATA zone. On success the old view becomes closed. On refusal the earlier mapping remains. A DATA descriptor cannot be opened twice at once. An out-of-order close can return EBUSY. A runtime object with an open referring view refuses `xfree`. Successful free invalidates its closed prepared views. For predictable cleanup, close all activations, release prepared descriptors and then free the runtime object. A loader object refuses an individual free.

### Executable overlays

The declaration below assigns two independent windows. `tables.c` supplies a bound DATA segment. `decoder.c` supplies a callable CODE segment. `main.c` owns the entry. The names and layout are illustrative; the kit’s buildable `fardata` example exercises this combination.

~~~make
$(eval $(call exe_program,inspect,.,main.c tables.c decoder.c,\
  ZONES=table=2+1:exec=4+2/code,OVERLAYS=decode@exec,\
  DATASEGS=index@table,PLACE=tables.c=index:decoder.c=decode,\
  STACK=512))
~~~

Here the table starts at 4000h and has one page of possible visibility. The overlay runs at 8000h in a two-page CODE zone. Entering it need not disturb the table. Two CODE segments bound to the same zone may link at exactly the same address. Their code identities differ. Permanent crossing code establishes the requested activation and ensures the predecessor mapping is restored before control returns. Direct calls can use generated veneers. Match the SDK’s `__banked` declaration and definition where using its explicit banked convention. An ordinary function pointer into a hidden segment lacks the information needed to make that transition.

@plate code-crossing

Use `PLACE` for explicit module or archive-member placement. `PERMANENT` keeps handler source and its reachable closure available. `PRIVATE` allows selected CODE-local state and constants to accompany their segment and rejects external references. A data-only segment targeting a CODE zone follows CODE activation rules. Use a DATA zone for a table you intend to inspect through ordinary DATA views. The build emits `ZONE_name` and `SEG_name` symbols in upper case. Use the generated header when zones or segments are added or reordered.

When a plan fails, identify the scarce quantity. A contiguous run short by 90 bytes is a different problem from an exhausted object slot, activation pool or permanent stack. Moving a 2 KiB helper can cost a complete 8 KiB home interval if it requires a new zone. Sometimes a smaller permanent closure, a borrowed read buffer or a better arrangement of already-declared zones recovers more space. Rebuild and inspect the report, including the return paths and data relocated with the code.

# 9 | Console, input and peripheral ownership

A portable application can ask for a byte, a key, a relative motion report or a controller sample. Those are four different units of input. Reading a console byte is suitable for a line protocol. Waiting for a decoded key is suitable for navigation. Treating every byte from an arrow sequence as an application command can turn a single press into Escape followed by printable debris.

### The console as a pair of bindings

The configured console may combine video, HID and serial services, or use a serial transport. `console_info` queries capabilities and geometry. `console_read` issues a nonblocking read; `console_poll` checks readiness. `getchar` waits through empty reads and EAGAIN. `console_readline` edits into a caller-sized buffer, requires space for a terminator, and can leave an unterminated partial buffer on error. Report failure before treating the buffer as a string.

Console output has process-local buffering. `console_write` can buffer a short operation or submit a larger one directly. `putchar` returns the byte even if a flush failed. `console_flush` clears the queued length before sending and can discard a batch after failure or a short transfer. For a prompt that must be sent before reading, explicitly flush and inspect the returned result. Console logging is a poor sole record of a disputed write to storage. Store diagnostic counters separately until normal output is available again.

### Keys, mice and two controller ports

`key_poll` returns a decoded key code or KEY_NONE. Keep the full `key_code_t` until special keys have been tested; arrow and function keys exceed the byte range. Escape alone has to be distinguished from the prefix of a terminal sequence. Let one decoder consume the stream. The key poll path can collapse a negative input error into KEY_NONE. Use a readiness or lower-level interface that preserves errors when a dead transport must surface to the UI.

A mouse report contains flags, button state, pressed edges and signed relative x, y and wheel deltas. Reading consumes the accumulated controller changes. The high-level tracker maintains bounded position and accumulated press information. Sample once, apply its movement and distribute the resulting application event to interested controls. A second raw read for the same frame may already have consumed the transition. Clear accumulated edges when the application has acted on them. Choose pixel or cell units before applying hit tests.

The JOY provider exposes two controller instances. Raw direction/button signals are active-low. Use `joy_dirs` for direction decoding and `joy_key` for keypad decoding from the same sample. `joy_read_call` preserves status separately from the raw byte. An idle code can also mean an absent pad. For a menu step, compare the new sample with the previous one. For continuous movement, integrate the held state against elapsed time. The decoder supplies the electrical interpretation; the application supplies the repeat policy.

### Exclusive serial and sound

`serial_hold` obtains an exclusive binding, validates type and direct-I/O capability, then caches the negotiated ports. `serial_getc_wait(0)` polls once; a nonzero timeout is measured in nominal ten-millisecond polling units at 10 MHz. Interrupt time can extend it. `serial_rts` changes RTS through the cached control port. `serial_write` and `serial_putc` have their own progress and timeout contracts. Release the hold with `serial_release`. Its local cache is cleared before unbind, so another direct operation cannot safely be used to test whether remote hardware recovered.

Likewise, the raw SOUND path uses `sound_open` and `sound_info` to obtain the available chip capabilities. `sound_write` submits register traffic in the provider’s representation. `sound_out` issues direct output to a port you have negotiated and own. It has no way to establish that ownership on your behalf. Do not combine independent writers to the same PSG registers while a higher-level music engine maintains a shadow of their values. Either serialize through the owner that knows the shadow, or release the session and reinitialize a known state.

# 10 | Events, clocks and real-time delivery

Time on the Zephyr-80 has three useful interfaces. A foreground counter measures elapsed time. A deferred notification can advance bounded application work when a service period expires. An NMI route serves a much narrower hardware deadline. Confusing the three usually works at light load and fails as soon as a redraw or a card transfer occupies the foreground.

@plate timing-tiers

### Measuring elapsed time

`timer_open` binds and verifies TIMER. `timer_now` writes a 32-bit snapshot on success. Counts represent 25.6 µs. Subtract successive readings at unsigned 32-bit width, keep the observation interval within the wrap period, then convert the difference. `timer_us` performs target-width arithmetic whose intermediates can overflow on large inputs. `timer_wait_us` uses a rounded-down conversion and a bounded stall check. It is a polling wait, not a precision guarantee about the earliest instruction that can execute afterwards.

For a periodic task keep a boundary, a period and the new observation. If the boundary is 9000, the period is 400 and the counter reads 9910, two periods are due. Advance the boundary to 9800, leaving 110 counts toward the next update. Setting it to 9910 loses that fraction on every late pass. Limit catch-up deliberately. A clock display can jump to the correct value. A synthesizer must decide how to account for every tick or report dropped time.

### Registering a notification

Open the source and create permanent callback state before registering `notify(handle, handler)`. For TIMER, arm it by passing a positive count period to `timer_event`. If arming fails, remove the registration while its state remains usable. At shutdown, stop the source with period zero, remove notification with a null handler and unbind the handle. Check each transition before recycling its storage. Disarming a source, removing its callback and releasing the underlying device are separate acts.

The callback receives `count` and `missed`. Treat the arguments as delivery accounting. Multiple elapsed periods can arrive in a single invocation. Record missed delivery or backlog separately from the number of entries into the handler. A beat display that increments once per callback can gradually fall behind even though its timer periods have remained regular. A musical callback can advance by the delivered count and retain missed posts as a separate diagnostic.

Delivery runs through a trampoline on the permanent process stack, with interrupts enabled. A retained frame allows the nucleus to resume the interrupted computation when the handler returns normally. This is an application continuation, not a new schedulable process. A handler cannot enter a CODE segment or close a view established by the interrupted foreground. It may use scoped DATA views under the event rules. Aim to do less: record a bounded fact, or call a specifically supported permanent tick closure, and leave transport and layout to the foreground.

A single-byte “please repaint” flag can coalesce several changes. Clear it before repainting so an event during the paint requests another pass. That protocol tolerates multiple events collapsing into one. A two-byte count transferred between handler and foreground needs an appropriate synchronization protocol. `volatile` asks the compiler to access memory; it cannot make two Z80 byte accesses indivisible. Likewise, preservation of low syscall scratch at delivery does not make FILE cursors, console buffers or text-screen state reentrant.

### A notification with one byte of state

A cursor blinker can discard repeated requests for the same redraw. Its handler should have no opinion about the cursor location. Place the following fragment in a permanent module. The foreground can clear `redraw_due` before drawing the current state. An event arriving during the redraw then requests another pass.

~~~c
#include "kos.h"

static volatile unsigned char redraw_due;

static void request_redraw(unsigned int count, unsigned int missed)
{
    if (count || missed)
        redraw_due = 1;
}
~~~

Pass `request_redraw` to `notify` with the live TIMER handle. Arm with `timer_event` only after registration succeeds. If arming fails, remove the registration and check that cleanup before retiring the module’s state. To stop, disarm with period zero, unregister with a null handler, then unbind. For delivered notifications the nucleus drains two saturating 16-bit counters. A post matching the recorded low-page identity increments pending, while an identity mismatch increments missed. A redraw flag can treat either as a reason to refresh. A sequencer should distinguish the counts when deciding how far to advance musical time.

### Real-time ownership

`rt_info` reports an admitted common region and whether the route is free, held by the caller or held by another process. A query promises no future reservation. The common RT region is F000h–FCFFh, below the IM2 table. An NMI may arrive between an update to the mapper’s software mirror and the corresponding hardware write. A handler cannot rely on a temporary address window, select another map or switch to an arbitrary application stack. Retain only the instructions, data and bounded register saves the RT path explicitly supports.

`rt_open` coordinates handler registration and setup of the IOC clock. `rt_rate` changes clock rate, `rt_gap` adjusts the supported gap and `rt_close` attempts clock and route cleanup. Route registration alone does not stop or start the clock. Order installation so that the handler and sample bytes are usable before delivery becomes possible. The PCM library embodies this design; ordinary applications can use its foreground service and status interfaces without writing their own NMI handler. Chapter 15 gives its ring and staging budgets.

# 11 | Readers, streams and I/O budgets

The useful abstraction for a decoder is a question: “Can you give me these bytes at this offset?” A `kos_reader_t` answers with a borrowed context, an absolute-read callback and a captured logical size. Copying the three fields is inexpensive. Copying them creates no new storage, file cursor or ownership. The caller that supplied the backing must keep it usable until the last consumer is finished.

### Choosing an adapter

| Backing | What must stay alive | Observable side effect |
| --- | --- | --- |
| Raw FILE handle | Source record and binding | Construction seeks to END; subsequent absolute reads move the shared cursor |
| Buffered FILE stream | Open stream and its buffer state | Size capture and reads seek the stream |
| Memory | Source record and all addressable bytes | A 32-bit logical size cannot extend a 16-bit pointer’s reach |
| KRES resource | Resource, parent container and adapter context | Separate logical cursors can still serialize on one backing file |

A custom callback must return at most the requested length, zero on end or a negative error, and ensure a positive count is representable as target `int`. `kos_reader_read_full` checks the logical extent, loops through short progress and reports a premature zero as EIO. A failed exact read can leave the destination prefix modified. Parse a record into temporary storage, admit its length and values, then publish it to the rest of the application. A partially overwritten live record is an especially poor place to keep the pointer to the next read.

### The cost of getting a byte

A read through the card filesystem crosses the SDK gate, resolves the handle, describes the caller’s pages, dispatches to a provider and may require IOC command and bulk traffic. At return there may be bookkeeping, copies and buffer accounting. Several layers have fixed setup costs. Grouping adjacent bytes into a single request can amortize them. Growing a request until it monopolizes the foreground introduces a different cost for a player or an interactive program.

Measure both the useful bytes and the elapsed interval for the complete operation. A submitted frame, accepted command or filled SDK buffer is a valid intermediate measurement when labelled as such. For a consumer’s deadline, include the time until the consumer can actually use the bytes. A cached second pass over a file answers a different question from the first read after a cold open. Report the image, mode, medium, buffer size and workload with any timing.

For measured 512-byte reads, 4 KiB refills and prepared mapping transitions at 10 MHz, see [Appendix A](#app-a). Its tables distinguish cache state and buffer location.

### Using the stream planner

`fmeasure(stream, timer)` attaches a borrowed timer and resets refill statistics. Exercise the stream, then call `fstats` before closing it. Measurements include the number of refills and their min, max and integer mean in TIMER counts. With no recorded refill the result is ENOENT. Clock read failures and counter wrap can distort a sample. Keep enough context to detect implausible results.

`stream_plan` accepts rate in bytes per second, a period in counts, chunk size in bytes, measured mean and worst in counts, and a safety factor; zero selects two. It estimates millibytes per period, refill spacing, chunk-rounded prefetch, startup time and utilization. Its feasible flag is a utilization-below-50-percent heuristic. The implementation uses bounded integer arithmetic. An overflowing product or unrepresentative timing sample can produce a plausible percentage with no practical meaning.

Suppose a producer has 1,536 ready decoded samples at 12,000 samples per second. It has 128 ms of material. A storage read taking 70 ms plus an uninterrupted 65 ms repaint consumes that budget before the next page can be published. The average throughput across a song could be excellent. Splitting the repaint or publishing complete pages earlier addresses the actual missed deadline. For a command stream that includes long waits, bytes alone cannot give an equivalent duration. For a tracker, the next order boundary supplies the useful measure of slack.
