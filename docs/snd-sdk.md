# Audio, streaming and real-time output

## Choosing an audio path

Sound in KonaOS follows the same division of responsibilities as graphics. The resident driver owns access to the hardware and provides a register-level interface. It does not need to understand notes, tracker orders, instrument envelopes or audio file formats. Those are application policies implemented by the optional sound SDK.

The choice of playback representation determines what work the target must do and when it must do it. A manual note is a small program describing how a voice should evolve. A tracker song represents music as patterns, instruments and effects, allowing the target to interpret that information in musical time. A pre-rendered register stream has already performed much of that interpretation on the host and contains output instructions and waits. PCM instead represents the waveform itself and has to deliver successive samples to the DAC at a much higher, regular rate.

| Playback path | Source representation | Time-critical target work | Foreground responsibility |
|---|---|---|---|
| Manual PSG | Note/voice program | Advance voice programs and emit register changes | Compile and install voice programs |
| ZTR | Orders, patterns, instruments, macros | Decode events, advance effects and render voices | Load resident tables and prepare orders |
| ZVG | Pre-rendered register writes and waits | Consume commands at their scheduled ticks | Refill the command ring |
| PCM | Encoded sample stream | Output one decoded sample per NMI | Read, decode and publish sample pages |

These paths are useful for different applications. A tracker needs the musical structure of a ZTR song. A game with a fixed soundtrack can trade larger pre-rendered streams for less musical interpretation on the CPU. A sound effect that lasts only a few notes can use manual voice programs. PCM can reproduce arbitrary sampled sound but consumes sustained storage bandwidth and real-time CPU time. Choosing among them is an engineering decision about source size, memory, deadlines and musical behavior, not simply a choice of file extension.

## SOUND sessions

A session owns an exclusive SOUND handle and chooses DIRECT port output or BATCH provider output. Foreground code opens/reads/decodes/refills backing resources; resident tick code consumes published in-memory state. PCM instead installs a common NMI image and uses IOC RT-clock ownership. The session uses the negotiated interface rather than relying on a fixed physical driver location.

### Hardware state and musical state

The sound card's PSG registers describe the sound the chips are generating now. They do not describe why the chip has that period or attenuation, when the next note begins, or whether the note is in the release portion of an instrument. The library translates its musical state into changes to the hardware's registers.

The four SN76489 chips provide three tone channels and one noise channel each, forming sixteen logical voice positions. A tone update can require a pair of latch/data writes. Noise control is also coupled to the chip's third tone channel when noise uses that tone's clock. Consequently, voice ownership is not merely a count of free notes: a program must respect the physical association of tone and noise within a chip.

The manual and tracker engines maintain desired hardware state and a shadow of what the output path believes has been sent. Repeated output of an unchanged value is normally unnecessary, while a noise phase reset can require an intentional repeated write. A newly acquired card or failed batch must not be assumed to retain the shadow's values. DIRECT emits through the reported hardware ports. BATCH groups target/value operations into service calls. Both are ways to render the same ordered hardware updates, but their crossing costs and failure boundaries differ.

```mermaid
flowchart LR
    Manual["Manual programs"] --> Musical["Musical state"]
    ZTR["ZTR decoder"] --> Musical
    Musical --> Registers["Register output and shadow"]
    ZVG["ZVG stream"] --> Prepared["Prepared register commands"]
    Prepared --> Registers
    Registers --> PSG["PSGs"]
    Sound["SOUND ownership"] -.-> Registers
    PCM["PCM source"] --> Decoder["Foreground decoder"]
    Decoder --> Ring["Common sample ring"]
    Ring --> NMI["NMI"]
    NMI --> DAC["DAC"]
```

SOUND ownership belongs to the session, while individual musical engines may claim subsets of voices. Those are separate layers of ownership. The application also owns the lifecycle of its timer or RT clock, its backing readers and the memory that must remain visible while those callbacks execute.

## Manual, stream and PCM engines

Manual code compiles fixed-size voice programs; assembly advances sixteen descriptors and desired/shadow state. ZVG owns a byte ring and decoder. ZTR owns resident song tables plus whole-order buffers and a resident event/effect/macro engine. PCM owns compressed staging, decoded sample pages, patch state and NMI/foreground producer-consumer indices. Provider code retains hardware release/reset policy.

### Manual note programs

A manual voice program is a bounded executable description of a voice's progression through time. Foreground code converts the requested note, envelope and timing into that representation. The resident voice engine advances it on ticks and translates the resulting period, attenuation and noise state into chip output. Compiling once outside the tick path prevents the deadline-critical engine from repeatedly interpreting application-level notation.

This path is appropriate for a simple melody, notification or manually scheduled sound effect. It is not a full tracker or a CSM interpreter. The fixed-size per-voice program is a real capacity constraint: a complex envelope may require more representation than fits even if its musical duration appears short. Replacing a voice also changes its state before all compilation can necessarily succeed, so a failed compilation can leave the old voice stopped, as described below.

### Tracker music

A ZTR song contains reusable channel patterns selected by orders. Patterns describe sparse musical events rather than one complete set of register bytes for every tick. Instrument definitions and macros supply time-dependent changes. Effects can alter the progression of a voice, and an embedded note-divisor table supplies the pitches the song expects. These layers are interpreted by the player; a source authored in CSM or another host music tool is no longer dependent on that authoring language once converted to ZTR.

The player keeps the information that is repeatedly consulted resident: the order selections, compact pattern directory, instruments, macros and pitch/loudness data. The potentially larger raw pattern streams are loaded by order. For a song with many orders, this avoids keeping all of its event bytes in ordinary process memory. The pattern directory establishes which ranges must be read; the current order's per-channel cursor table lets the tick engine interpret those streams without filesystem access.

At a row boundary the resident decoder consumes the events due for the row, applies their effects and advances instrument/macro state on the relevant ticks. Its result is desired PSG state rather than an application's high-level note expression. This retains the musical semantics of the tracker format while keeping the host composition, allocation and authoring logic out of the target runtime. The [ZTR format](ZTR-Format.md) describes the file and effect vocabulary precisely.

### Pre-rendered register playback

A ZVG stream is a different abstraction. Instead of asking the target to interpret a row, instrument or macro, the producer has converted music to register commands and elapsed waits. The decoder consumes those commands from a small resident ring and knows when the next write is due.

A ring is suitable because the stream is sequential. The foreground can append bytes as they arrive; the tick side advances a separate consumption index. A multi-byte command must be fully available before it is consumed. A refill cannot publish its new tail while the data is still being written, and an incomplete command is not a legitimate end marker.

Pre-rendering shifts musical computation to the host, but does not eliminate timing work on the target. A tick may have several register writes due at once, and the foreground must supply the ring quickly enough. The player also has to retain the distinction between an explicit end of stream, an underrun and a backing I/O error.

### Sampled audio

PCM uses the DAC instead of interpreting music into PSG registers. The next sample must reach the device on the sample clock, regardless of how long an ordinary file or graphics operation takes. Deferred application events are appropriate for tracker-scale musical ticks, but do not provide the precise independent deadline required for this path.

The implementation uses the IOC real-time clock to produce NMIs and installs its handler and decoded sample state in common SRAM. This gives the sample consumer access to the same instructions and data while the CPU executes a process, a kernel gate or a driver. It does not create a background audio process: foreground code is still responsible for keeping the ring fed and dealing with stream state.

## Playback contracts

[Public declarations](../user/sdk/include/kos/snd.h) define session, instrument, voice, stream, PCM, status and service operations. `snd_get_info` still queries the provider after open; open is not the only SOUND IPC. DIRECT uses reported ports; BATCH flush uses bounded register/value pairs and can partially reach hardware before failure.

The player copies a reader descriptor but shares its callbacks, context and backing storage; it neither duplicates nor closes them. A reader must never return more bytes than requested. The [ZTR format](ZTR-Format.md) defines song records. Opening a song checks what the player needs to start, rather than validating every part of the file. `snd_set_rate` accepts 1–180 even without open and updates manual/active rates; it does not protect an already open song from caller changes.

### A shared source abstraction

The playback engines should not need a separate implementation for each way an application stores music. A reader provides read, seek and size callbacks plus context. The engine can retain that descriptor and later request another part of the stream. A ZTR inside a KRES container is logically the same byte sequence as a ZTR in its own file. The reader maps the logical offsets to the appropriate backing source.

A borrowed reader is not a second file handle or an independent cursor. The application must keep its context and backing object alive until the player no longer needs it. The foreground can seek to a pattern stream or refill a register ring, but the tick path cannot wait for a file or KRES operation. Permanent residency includes the data and code reached by the tick, not merely the entry routine that receives the event.

## Resident state and buffers

Each manual program has 86 bytes. The compiler reports overflow if an envelope expands beyond that space; repeated level transitions can make even a short envelope too large. Voice start/off clears the previous voice before compiling, so an error can leave the voice idle with a partly written program. The assembly initializer also leaves some registry, table and C-side flag state unchanged.

ZVG uses a 256-byte aligned byte-index ring with one slot empty. Foreground reads at most 64 contiguous bytes per refill and publishes tail after the bytes. ZTR retains orders, a six-byte compact pattern directory, instruments/macros, divisor/loudness and aligned core/companion/five macro pages. Each of two 1024-byte order buffers contains a 64-byte sixteen-channel start/end cursor table followed by selected raw streams; it is not a queue of prepared rows.

### Why the streaming units differ

ZVG and ZTR are both streamed, but they have different consumption patterns. ZVG's unit is the next complete register command, so a small byte ring can feed a sequential decoder. ZTR needs each channel's events for the current order. A ring of arbitrary fragments would complicate the decoder's ability to find those streams at the appropriate row. Double buffering complete orders gives the resident engine a stable, directly addressable set of cursors for the duration of an order.

```mermaid
flowchart TB
    subgraph ZVG["ZVG command ring"]
        Producer["Foreground writes complete commands into free space"] --> Tail["Publish tail last"]
        Tail --> Ring["Head → complete commands → tail; remaining space is free"]
        Ring --> Consumer["Tick consumes from head"]
    end
    subgraph ZTR["ZTR order buffers"]
        Prepare["Foreground prepares next order: cursor table and raw streams"] --> Publish["Publish only when complete"]
        Current["Resident tick reads current order: cursor table and raw streams"] --> Boundary["Order boundary"]
        Publish --> Boundary
        Boundary --> Swap["Exchange buffer roles"]
        Swap --> Current
        Swap --> Prepare
    end
```

The two ZTR order buffers are not a queue of expanded note rows. This is important for memory and CPU budgeting. Prefetch fills raw pattern data; decoding row events, effects and macros remains part of the time-critical resident engine. Keeping the whole order directly visible also avoids carrying a pointer into a transient DATA view across timer delivery.

PCM has a third streaming unit: a fully decoded sample page. It benefits from reading encoded data into a staging area in larger chunks, then publishing decoded pages independently. The consumer's cost and cadence should not depend on the source codec or storage access latency.

### PCM common region

Default compressed staging is 1 KiB at `F800h`; the decoded ring is eight pages at `F000h–F7FFh`. For this mode the PCM library requests up to 512 bytes at a time into a process-local buffer and copies the completed bytes into the RT staging area. The reader can use a normal channel transfer buffer throughout. External writable staging allows a twelve-page decoded ring through `FBFFh`. Producer keeps one page empty. State is in the `FC00h` page and the installed NMI image begins at `FC10h`, below the IM2 table. Borrowed external staging/reader contexts remain live through DONE until close, because information queries can reread metadata.

The real-time region is shared by system and working contexts. That makes it possible to keep the sample bytes and handler available throughout DAT transitions, unlike a normal process-owned DATA zone. The design must still preserve the stack and registers of whichever computation is interrupted.

```mermaid
flowchart TB
    subgraph Common["Default PCM common-memory layout"]
        Decoded["F000h–F7FFh: decoded sample pages
256 samples per page"]
        Staging["F800h–FBFFh: compressed staging"]
        State["FC00h–FCFFh: state and installed handler"]
        IM2["FD00h: IM2 table begins"]
        Decoded ~~~ Staging ~~~ State ~~~ IM2
    end
    Foreground["Foreground publishes complete pages"] --> Decoded
    Decoded --> NMI["NMI reads one sample at a time"]
    classDef address text-align:left;
    class Decoded,Staging,State,IM2 address;
```

With external staging, the decoded ring can occupy the additional four pages instead. The region belongs to the active real-time owner; an application must not use it as ordinary shared scratch. A query reporting availability is not itself the acquisition of that ownership.

## Preparing, servicing and ticking

Open acquires/negotiates ownership; foreground prepare/refill publishes complete data before tick-visible indices. Manual tick caps elapsed at 16 and adds excess to a wrapping overrun count under the caller-maintained single-stream rule. Resident engine/decoder/output closure and shared mutations must be serialized. Voice install/clear use DI followed by unconditional EI/RET rather than restoring entry IFF; NMI is not masked.

ZVG tick consumes only complete commands, retains incomplete head and counts underrun. END sets DONE without mute writes. Its underrun/error mute emits `9F/BF/DF` (three tone attenuators), not an explicit independent-noise mute. Stop invalidates/flushes whole-card shadow and can affect other desired manual output. Foreground service discards ZVG refill return and ultimately returns the ZTR service result; errors remain latched.

ZTR open reads resident sections forward in bounded windows, optionally checks resident-section CRC and claims voices only on success. Raw patterns are read later, not CRC-covered. Prepare accepts PREPARING/PLAYING/UNDERRUN, publishes order 0 only from PREPARING, and rejects an already READY call. Service attempts one successor order and latches read failure while returning zero. Complete refill publishes one byte last; later service can restore a due order after underrun. Resident tick decodes raw events and fuses effects, notation and five macro slots before rendering, tone 2 before noise. Pause retains song claims; stop forgets source and releases them.

PCM open parses into staging and checks available RT ownership, but this query is not acquisition. Prepare copies/patches the NMI image and prefills with at most 255 reads; play acquires route/hold/clock through `rt_open`. Service makes at most one reader request then produces available pages. NMI pushes AF, reads/OUTs one sample, advances its patched pointer, selects/wraps pages or replays the finished page at producer boundary, then restores AF/RETN. It makes no CALL, DAT switch or SP selection. Foreground publishes write-page only after a page is complete.

PCM pause sets the clock rate to zero but keeps the RT route and clock hold, then glides the DAC after the clock stops. Resume glides before restarting the clock and glides back if restarting fails. Stop and close clear local ownership even when a secondary RT or sound-card release fails.

### Known tick-path defects

Two bugs affect the tick path. If both streams are playing, ZVG clobbers HL and `snd_tick` reloads the ZTR count from L: with ZVG wait 200 and elapsed 1, ZVG leaves HL 199 and ZTR receives 199 ticks. Keep formats mutually exclusive. Separately, ZTR mute saves BC but derives its channel-cache address before restoring BC; emitted attenuation output overwrites B with the latch byte. The intended cache write can target another nibble-indexed channel. An unchanged-shadow early return can avoid that overwrite.

### The producer and consumer contract

In all three streamed paths, the foreground is the producer. It performs operations whose duration is not tightly bounded by the next output deadline: reading from a file, seeking to a resource offset, preparing pattern data or decoding samples. The consumer executes against already available resident data. Publishing a new index or order identity is the commitment that the producer has finished writing the data covered by that publication.

A tracker tick can advance row state and swap to an already prepared order. If the successor has not been published, it cannot make a blocking read and still preserve the timing model. The foreground service is responsible for recovering the due order when the backing source becomes available. Likewise the ZVG decoder must leave an incomplete command unconsumed until its remaining bytes arrive.

The PCM NMI follows an even stricter contract. The CPU's NMI entry has already pushed an interrupted PC. The installed handler saves AF, reads a decoded byte, writes it to the DAC, advances its read position and restores AF before RETN. At a page boundary it must decide whether the producer has published another complete page. If not, replaying a finished page is possible without reading unfinished data. Replaying keeps the handler away from unfinished data, but can produce an audible glitch.

```mermaid
sequenceDiagram
    participant Foreground as Foreground producer
    participant Ring as Common sample ring
    participant NMI as NMI consumer (sample clock)
    Foreground->>Foreground: Read and decode encoded source
    Foreground->>Ring: Write samples 0–255 into a free page
    Foreground->>Ring: Publish producer boundary after page is complete
    Note over Ring,NMI: Completed page is now consumable
    NMI->>Ring: Read next sample
    NMI->>NMI: Output sample and advance pointer
    opt Page boundary reached
        NMI->>Ring: Select next published page, or replay finished page
    end
```

The NMI makes no service call, performs no DAT change and does not select another stack. It must remain valid during the system's masked sections, including foreground mapper transitions and IOC operations. This is why the real-time clock and transport have a coordinated lane-timing contract. A conventional event callback with an arbitrary amount of C code would not be an equivalent replacement.

The RT route and the IOC clock are separate resources. Preparing common memory does not start sampling, and owning the route does not tell you whether the controller clock is stopped. Session shutdown must respect both lifetimes. See [Underruns, mute and cleanup](#underruns-mute-and-cleanup) for what can go wrong during release.

### Service intervals are derived from buffered time

A buffer's capacity has meaning only relative to its consumer. For a tracker with R rows per order, S ticks per row and F ticks per second, one ordinary order represents approximately `R × S / F` seconds of musical time, before effects or other changes to that progression. That is the useful scale for planning successor refill, not the size of the 1024-byte buffer by itself.

For PCM, each decoded page contains 256 samples. At a sample rate f, one page represents `256 / f` seconds. A ring with N pages and one slot reserved to distinguish producer and consumer positions can hold at most `(N - 1) × 256 / f` seconds of decoded sample data. For example, at 16,000 samples/s, the eight-page ring has at most 112 ms of decoded data and the twelve-page ring has at most 176 ms. These are arithmetic capacity ceilings, not recommended service intervals. The currently available fill, longest storage read, codec cost and scheduling margin reduce the time actually available.

A foreground application should measure its worst uninterrupted activity, not only its average frame time. A single long image upload or filesystem operation can exhaust the buffer even when average throughput is adequate. Scheduling regular service calls between bounded chunks of work makes the producer's deadline visible in application design.

### Worked example: a tracker song during a redraw

1. Acquire SOUND and open the source reader. `snd_ztr_open` retains resident tables and the reader context for later pattern fetches. Keep its backing FILE or resource open.
2. Prepare the initial order, then start playback. Have a permanent timer handler advance the ZTR tick engine using elapsed counts. The handler needs its complete code and data closure while application segments change.
3. Between drawing operations, run `snd_ztr_service` in the foreground to prepare a successor order. The publication byte becomes visible only after its contents are ready. Monitor the player status and latched error even when service returns zero.
4. When playback ends or source I/O fails, disable tick delivery before stopping playback and releasing the session. Release the reader backing last. A pause retains voice claims.

A ZVG player refills a command ring instead of preparing tracker orders. A DAC player publishes decoded sample pages for NMI. A large screen redraw can starve any of these producers. Choose the maximum uninterrupted drawing interval using actual refill cost and the time represented by the prepared data.

### Stopping playback is an ownership transition

A player can finish interpreting its source before the application has stopped delivering timer callbacks. A backing reader may still be needed for metadata or a final service operation. A paused tracker retains its voice claims rather than becoming indistinguishable from a closed player. PCM pause retains its route and clock hold while stopping the sample pulses. These are distinct states and should be handled as such.

On normal shutdown, stop the delivery mechanism before retiring its code or data, stop/close the stream, and release the backing source and sound session in the order required by their contracts. For PCM, ensure the RT clock and installed route are dealt with before freeing storage that the real-time path depends on. Close attempts to release the hardware, but ignored cleanup errors can leave a peripheral active.

## Caller-buffer phrases

`#include "kos/snd.h"` exposes a foreground parser, compiler and borrowed-program
player. Parser and compiler are separate archive members; a manual-only consumer
extracts neither. There is one assembly voice engine for manual and phrase
programs. No phrase parsing, envelope compilation, allocation or source I/O runs
inside `snd_tick`.

```c
static snd_phrase_event_t events[16];
static uint8_t program[512];
uint16_t count, error, bytes;
/* Define instrument 0 and open the sound session first. */
if (snd_phrase_parse("c4@8 e4@8 g4@8 | ~@4", 8,
                     events, 16, &count, &error) == 0 &&
    snd_phrase_compile(events, count, 0, program, sizeof(program), &bytes) == 0) {
    if (snd_phrase_start(0, program, bytes) == 0) {
        /* Keep program resident and immutable while timer callbacks tick. */
        /* ... foreground application work / snd_service ... */
        snd_phrase_stop(0);  /* detaches now; silence reaches output next tick */
    }
}
```

Use permanent application storage for asynchronous programs; a transient DATA
view or a local array that leaves scope cannot be borrowed safely. The player
cannot prove an allocation's lifetime or mapping. For conservative safe reuse,
stop, explicitly silence or close every borrowing voice before modifying storage,
even if playback seems complete. The same immutable program can feed two voices.
Natural END releases internal active ownership; the API deliberately has no
completion query. A new start refuses an active manual or phrase voice. Manual
note_on/for/off refuse an active phrase, and stream reservations and noise-rate 3
coupling apply in both admission orders. `snd_phrase_stop` is idempotent for an
inactive voice and refuses a different current owner. Explicit `snd_voice_silence`
and close can terminate a phrase.

### Grammar and output state

The parser accepts whitespace-separated lowercase `c d e f g a b`, optional `#`
or `b`, and one octave digit 0–7; `~` is a rest. A token may append `@` followed
by decimal ticks 1–65535. A standalone `|` is ignored. Attached bars, uppercase
notes, signs, declarations, braces and CSM operators are errors. Whitespace is
ASCII space, tab, CR, LF, vertical tab or form feed. Default ticks must be nonzero.
Empty, whitespace-only and bars-only input produces zero events.

Notes use the SDK's A0-based numbering: `a0=0`, `c4=39`, `cb4=38`, `b#3=39`.
Apply the accidental before range checking: `c0` is below the table and fails.
Octave 8 spelling is outside this grammar, even though the SDK table has higher
indices. Custom divisor tables keep the same indices; phrase compilation rejects
a selected divisor above 1023 rather than creating an invalid program.

Text is NUL-terminated and at most 65534 bytes; 65535 is the success error-offset
sentinel. Event capacity/count is at most 16383, so four-byte target records do
not overflow a 16-bit span. On failure, written is 0 and event storage is untouched.
The error offset is the byte offset of the offending token start, including
capacity failure; invalid arguments/overlong input report 0. Required output
pointers and text must be nonnull; capacity>0 requires event storage. Capacity 0
can accept an empty phrase. Parsing is not a sizing API.

`SND_PHRASE_NOTE` events carry a valid SDK note; `SND_PHRASE_REST` has canonical
note 0. Both carry nonzero 16-bit ticks. Compiler instrument ids refer to defined,
copied tone instruments. Compile needs no sound session or voice and does not
publish playback. Passing NULL buffer computes the exact required bytes including
terminal silence/END, regardless of capacity. A zero-event compile produces a
silent terminating program. Each note uses note_for's attack/decay/gate/release
shape, followed by its full silent tail; a rest explicitly holds silence. Long
runs split before 16-bit overflow. Standalone manual-note bytes retain their
existing terminal behavior.

Compiler failure sets written 0 and leaves output storage untouched. Invalid
arguments/events/instruments and unrepresentable byte counts return `-KOS_EINVAL`;
insufficient byte capacity returns `-KOS_ENOSPC`. Inputs, output buffers and output
scalars must not overlap each other; compilation destinations must not overlap
borrowed playback programs. These are caller preconditions, not portable dynamic
alias/lifetime checks. All input spans must be readable and target-addressable,
and all output spans writable for their stated capacity.

### Publication, validation and timing

Start accepts only a fully readable, bounded tone program in ordinary application
addresses 0100h–DFFFh, with no address-wrap. Legal operations are 10-bit PERIOD,
linear ATTEN, positive WAIT8/WAIT16 and exact final END preceded by silence. NOISE,
unknown operations, truncated operands, trailing bytes, zero waits and more than
four immediate commands between waits are refused. Caller immutability preserves
the validated termination bound. Invalid calls preserve playback.

New phrase publication and detach atomically update cursor, active owner and work
flags while preserving entry IRQ state. They use the existing common IRQ-source
sentinel to repair the Z80 LD A,I sampling-boundary race; PCM NMI does not touch
that sentinel or phrase state. This guarantee belongs to the new primitive;
existing manual install/clear still use unconditional EI. Foreground setup APIs
remain serialized and callbacks must not reenter them. Stop detaches before it
returns; pending mute is consumed by the next tick, or close flushes it before
release.

The measured two-voice ordinary-tick limit is 22,500 attributed library T-states,
with per-window cost at most an equivalent internal-program workload plus 10%
and 256 T-states. Attributed engine/shadow/dispatch cost excludes SDK syscall
wrappers and system/IRQ/provider execution. End-to-end service cost is recorded
separately. Catch-up remains capped 16; parsing T-states/token is informational.
Physical board timing is pending.

## Standalone sound examples and authoring

The unpacked SDK's `examples/Makefile` builds `snd-notes`, `snd-ztr-file`,
`snd-ztr-kres` and `snd-zvg`. Each has a same-name README with build/run commands.
The note example plays a chord followed by a timer phrase. Reader examples play
120 timer ticks and then stop, so their sources remain alive for the complete
demonstration. File-backed ZTR and ZVG readers borrow an open file handle.
The KRES reader borrows the resource. Keep each source open until the decoder
closes. Timer setup unwinds partial subscriptions on failure.

The examples use a 16 KiB CODE window at 8000h for foreground work and
terminal output. The timer handler in `snd-example.c`, tick routines and
their shared state stay mapped across both overlays. Keep playback service
and presentation calls in the foreground.

`make snd-assets` converts shipped `RunawayCircuit.csm` and `night-market.txt`
using `tools/snd/csmc.py`, `csm_language.py` and `fur2ztr.py`. The SDK includes
[CSM language](csm-language.md) and [ZTR-Format.md](ZTR-Format.md). No external
song checkout, source-tree headers or libraries are required.

## Serialization and ownership

Only one of ZVG/ZTR may be tick-active under `snd_tick`. Both formats can open with disjoint voice masks, so the application must keep them from ticking together. Manual/stream claims and active manual voices are different checks. Keep tables, tick closure and backing reader lifetime valid until stop/close; foreground file I/O never belongs in the resident decoder/NMI.

PCM query-before-install does not prevent a competing RT user or same-process handler conflict; caller serialization is required before common-memory writes. Observe wrapping page/replay counters often enough; a live two-byte read pointer is not an atomic snapshot. Ring capacity alone does not specify milliseconds without sample rate.

## Underruns, mute and cleanup

The [known tick-path defects](#known-tick-path-defects) above also affect elapsed-count delivery and mute cache updates.

Opening or refilling a song can fail after changing tables, voice masks, staging buffers or output, even when the state and error fields are reset. ZVG reaching DONE does not mute the chip, and its three-tone mute leaves the independent noise attenuator untouched. A failed or short BATCH can be discarded after some register writes have reached the chip. Invalidating the software shadow does not undo those writes.

If PCM input ends early, the player marks the source exhausted and drains the buffered samples instead of returning `EIO`. After the initial checks, the codec expects valid blocks. A metadata query can fill numeric fields before a later name read fails. Samples already published remain available after errors, and a midpoint drain page can repeat until foreground service notices. Stop/close can return void or zero after ignoring a shutdown error, so that result alone does not tell you whether the hardware stopped.

## Timing and capacity

The configured capacities are sixteen voices, 86-byte manual programs, 60-pair batch output, 256-byte ZVG ring and two 1024-byte ZTR order buffers. ZTR has separate fixed order/pattern/instrument/macro capacities in [snd_private.h](../user/sdk/snd/src/snd_private.h); a song within the format limits can still exceed the player’s tables.

Ticks must complete within the application's chosen service/timer budget. ZVG may issue repeated resident WRITE commands within one tick with no independent per-tick instruction/write bound. Measure the longest tick with the chosen stream and leave foreground time to refill. Listen to and measure the output on the board when evaluating sound quality.

## Acceptance crosswalk

| Behavior | Maintained evidence |
|---|---|
| Strict grammar, diagnostics, null/capacity/overflow and untouched outputs | `tests.test_snd_phrase.TestPhraseHost`, `TestPhraseParserCost` |
| Exact sizing, envelope bytes, long waits and silent gate/release tails | `TestPhraseHost`; target `TestPhraseReplay` and hand-computed WAIT boundary model |
| Two voices, completion, stop/reuse/restart, close and IFF boundary IRQs | `TestPhraseReplay`, `TestPhrasePublication` |
| Stream/noise reservation in both directions | `tests.test_snd` ZTR/ZVG ownership cases; phrase host noise case |
| Manual archive isolation and five linked-size/stack variants | `tests.test_sdk_package` sound matrix plus manual/memory fixtures |
| Unpacked SDK tools, two local conversions and all four example runs | `TestSdkPackage.test_sound_tools_assets_examples_and_link_matrix` |
| Normal tool test discovery | `tests.test_snd_tools`; direct tools discovery also runs |
| 50/60 Hz × DIRECT/BATCH × ZTR/ZVG/twelve manual voices | `TestSoundTimingMatrix` |
| Timer ZTR plus 128-glyph 4x6 foreground rows, 600 ticks with zero failures | `TestPhraseStress` |
| Manual envelopes, ZTR/ZVG oracles and PCM preservation | `tests.test_snd`, `tests.test_snd_oracle`, `tests.test_snd_pcm` |

The graphics stress fixture keeps its timer callback/decoder/output closure and
shared state permanent, while foreground setup/service and glyph code use the
supported CODE aperture. It renders 128 four-pixel glyphs across the complete
512-pixel row, without clipping away workload. Link placement and replay mapping
checks establish software residency; neither establishes electrical hardware
behavior.

### Measured software footprints and timing

The ordinary address space starts at 0100h and has stack top E000h. These
current linked examples retain at least 512 bytes below the allocated stack;
image bytes include constants, SDK runtime bytes and linker padding across
the placed layout. The gap is the stack base less 0100h, image and BSS.
Use the placement report for individual overlay sizes. The packed executable
also carries the separate overlay payloads.

| Consumer | Image bytes | BSS bytes | Stack bytes | Gap below stack |
|---|---:|---:|---:|---:|
| Manual-only fixture | 50,110 | 2,101 | 384 | 4,493 |
| Phrase (`snd-notes`) | 53,696 | 2,002 | 512 | 878 |
| ZVG (`snd-zvg`) | 53,694 | 2,174 | 512 | 708 |
| Memory ZTR fixture | 50,640 | 1,646 | 384 | 4,418 |
| File ZTR (`snd-ztr-file`) | 53,674 | 2,204 | 512 | 698 |
| KRES ZTR (`snd-ztr-kres`) | 52,850 | 3,085 | 512 | 641 |

Factored manual code grows 527 bytes and BSS 16 bytes against the measured
source baseline using the same linked consumer and every changed extracted
member, including ZTR ownership admission; the three phrase members add 2,948 code bytes and no static
BSS. Caller event/program arrays are additional application storage. The parser
cost is 44,713 T-states for five mixed note/rest tokens (8,942.6 per token),
including both validation and publication passes; this is informational.

| Two-voice workload | Library T-states | All application T-states | Wall T-states |
|---|---:|---:|---:|
| DIRECT, elapsed 1 | 9,330 | 9,446 | 9,446 |
| BATCH, elapsed 1 | 20,768 | 25,058 | 57,378 |
| DIRECT, four immediate commands, elapsed 1 | 10,804 | 10,920 | 10,920 |
| BATCH, four immediate commands, elapsed 1 | 22,242 | 26,532 | 58,852 |
| DIRECT, elapsed 16 | 15,238 | 15,354 | 15,354 |
| BATCH, elapsed 16 | 26,676 | 30,966 | 63,286 |

These maxima include invalid-shadow refresh, starts, note/rest transitions and
END. The four-command admission-limit case is also measured; its equivalent
internal-buffer BATCH maximum is 22,261 T-states, within the comparator. These
are defined workload measurements plus a bounded-command proof, not exhaustive
measurements of every possible bytecode/instrument/address combination. The
ordinary-tick 22,500 library limit and per-window comparator apply to elapsed 1;
elapsed 16 is separately bounded catch-up evidence. At the simulator's 10 MHz
CPU clock, 50/60 Hz provides 200,000/166,666 T-states per period. The separate
format matrix's worst wall cost is 76,339 T-states (twelve manual voices,
BATCH refresh), below either period. The graphics stress completed 600 ticks per
mode/rate with zero underruns, overruns or missed events, rendering 930/887 full
rows in DIRECT/BATCH at 50 Hz and 773/742 at 60 Hz. Physical timing remains pending.

## Implementation locator

| Source | Responsibility |
|---|---|
| [Session](../user/sdk/snd/src/snd.c), [card](../user/sdk/snd/src/snd_card.c) | Exclusive SOUND/direct/batch setup |
| [Manual compiler](../user/sdk/snd/src/snd_manual.c), [voice engine](../user/sdk/snd/src/snd_voice.asm), [output](../user/sdk/snd/src/snd_out.asm) | Programs, desired/shadow state and ports |
| [Tick dispatcher](../user/sdk/snd/src/snd_tick.asm), [ZTR-only entry](../user/sdk/snd/src/snd_tick_ztr.asm) | Elapsed accounting and output closure |
| [ZVG producer](../user/sdk/snd/src/snd_zvg.c), [decoder](../user/sdk/snd/src/snd_zvg_dec.asm) | Ring, command consumption and mute |
| [ZTR producer](../user/sdk/snd/src/snd_ztr.c), [decoder](../user/sdk/snd/src/snd_ztr_dec.asm) | Whole-order publication and event/effect/macro playback |
| [PCM foreground](../user/sdk/snd/src/snd_pcm.c), [NMI image](../user/sdk/snd/src/snd_pcm_rt.asm), [codec](../user/sdk/snd/src/snd_pcm_dec.asm) | Staging, ring and real-time sample output |
| [RT wrapper](../user/sdk/src/rt.c), [kernel RT](../kernel/syscall/rt.c), [PCM tool](../tools/pcmconv.py) | Route/clock ownership and host encoding |

## Further reading

[Devices](devices.md) · [Memory/RT](memory.md) · [Readers](filesystem.md) · [ZTR format](ZTR-Format.md) · [CSM language](csm-language.md) · [SN-Track UI](sntrack-ui.md)
