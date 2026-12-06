# 15 | Sound, scores and sampled audio

A sound chip carries on playing its last register values while the CPU works elsewhere. This is a valuable property for a held note and an inconvenient one at the end of a song. A player must take responsibility for two distinct endings. It can run out of instructions to play, and it can put the hardware into the state it wants the listener to hear next.

### The four-chip instrument

The Afternoon Blend card has four SN76489s, each with three tone channels and one noise channel. Sixteen logical voices follow that organization. Acquire SOUND through `snd_open`, inspect `snd_get_info`, and choose the required output path. DIRECT emits through the negotiated ports. BATCH sends ordered register/value pairs to the provider. A partial batch can already have changed a chip. Discarding a software shadow cannot reverse a register write. A sound session is exclusive at the device level. Within the session, engines also claim voices. A spare channel on chip three does not entitle a second process to acquire the device.

For short cues, set a tick rate (1–180 Hz), define an instrument and start a tone with `snd_note_on` or `snd_note_for`. Eight instrument definitions are available. Manual programs compile into a fixed 86-byte area per voice. A complicated series of envelope changes can overflow that area. A failed start can clear a preceding note. Audition instruments before relying on a particular transition in a live score. Defining an instrument with a noise type does not make the note-start path accept noise voices. Use `snd_set_noise` for direct noise configuration. Note-off can start a release. Use the voice-silence operation when an immediate stop is intended.

### Decide what the clock consumes

| Engine | Foreground prepares | Clock consumes |
| --- | --- | --- |
| Manual | Voice programs, rates, note changes | Changes in pitch and attenuation |
| ZTR tracker | Tables and the next complete order | Row events, effects and instrument macros |
| ZVG register stream | Encoded commands in a byte ring | Waits and PSG writes for the selected chip |
| PCM | Whole pages of decoded unsigned samples | One byte to the DAC per sample NMI |

Deliver elapsed musical ticks through resident code whose data remain visible. The manual tick entry and the ZTR-specific entry have different responsibilities. Use the one appropriate to the active engine, once per delivery. Do all source reads and service work in the foreground. Never activate ZVG and ZTR together under `snd_tick` in this edition. The shared path can pass ZVG’s remaining wait count to ZTR as elapsed ticks. Another current defect can leave the wrong channel’s attenuation shadow updated after a tracker mute. A music editor that needs a known silent boundary should establish and verify that boundary when changing engines.

### From score to native song

CSM separates what is played from where it is played. A pattern contains notes, rests and musical transformations. A section assigns patterns to roles. An instrument specifies articulation, an orchestra layers roles onto routes, a scene enables layers and a form sequences sections and scenes. The target block resolves routes onto the four physical chips. A required layer needs a feasible allocation. A score with four simultaneous independent tone parts all constrained to one chip has asked for more oscillators than that route supplies.

Read a pattern such as `pattern call = | c4 e4 g4 ~ |;` inside a song declaration. The three pitches and the rest get their durations from the surrounding timing rules. At 60 ticks per second, five ticks per row and six rows per quarter, a quarter occupies 30 ticks, or half a second. Choose subdivisions that admit integral placement in the declared grid. A legato transition, a new attack and a rest leave different work for the target even if they occupy equal time on paper.

From `UserSoftware/SNTracker`, run `python3 tools/csmc.py input.csm output.ztr --allocation-report`. Inspect the actual mapping of tone and noise layers and check compiler success before taking an existing output file as evidence of this build. The compiler checks its encoded result. Native playback adds limits including the 180 Hz ceiling and the resident order-buffer budget. Test the densest order as well as the first one.

ZTR v1 has a 64-byte header, sixteen logical channels and a 96-entry divisor table. The order list identifies the pattern for each channel. A compact resident directory lets the foreground find the raw pattern bytes when the successor order becomes due. The two 1,024-byte order buffers each spend 64 bytes on sixteen start/end cursor pairs. That leaves 960 bytes for selected streams in a buffer. The optional content CRC protects resident sections. A successful header or CRC check says little about raw patterns that will be read halfway through a performance.

Open a reader, open the song, prepare from its initial state, start play, arm the timer, then give `snd_ztr_service` regular foreground time. Service publishes an order only after its bytes are complete. Inspect the player status and latched error even after a zero service return. READY describes the result of initial preparation. Repeatedly calling prepare while READY is a state error. Pause keeps voice claims. Disarm delivery before closing playback, its reader or the backing file.

### Commands versus samples

ZVG keeps a 256-byte ring with one slot reserved. Foreground refills take at most 64 contiguous bytes at a time. A command straddling the publication point must wait for its remaining bytes. A long wait costs little ring space and yields considerable time. A dense group of register writes can empty the same ring quickly. An explicit END reaches DONE without silencing the chip. Even the underrun mute sequence addresses the three tone attenuators and omits independent noise. Plan the final sound state in the stream and the session cleanup.

PCM drives a DAC at sample rate through the real-time NMI route. Use the kit’s `pcmconv.py` for preparing compatible input and check the selected encoding and sample rate against the player. The target supports unsigned 8-bit PCM and DPCM4 at 4,000–24,000 samples/s. Encoding affects storage and foreground work. The NMI consumes a decoded byte either way.

@plate audio

The standard ring consists of eight 256-sample pages at F000h–F7FFh. Compressed staging occupies F800h–FBFFh. Supplying at least 1,024 bytes of external staging allows twelve decoded pages. PCM state and the installed handler occupy the following common area starting at FC00h. The handler must be callable regardless of the interrupted working map. It reads the published sample, writes the DAC and advances its own state without a mapping change or a file operation.

At 16 kHz a page lasts 16 ms. With one slot reserved, the eight-page ring holds at most 112 ms of available samples, the twelve-page ring 176 ms. Actual slack is the present fill. If the producer falls behind at a page boundary the consumer can replay a finished page. Count underruns as well as samples played when judging a result by ear. A click once per file seek can vanish on a warm cached run.

`snd_pcm_open` checks RT availability. Prepare patches the common image and prefills before play acquires the route and clock. Serialize this entire sequence against competing users of common RT memory. Service performs at most one reader request per invocation and produces complete pages. Pause stops pulses while retaining the route and clock hold. Resume restarts them. On final shutdown, retire the clock and route before releasing the bytes they address. Cleanup can discard local ownership after a secondary release failure. Treat an unexpected active peripheral as an outstanding fault.

# 16 | Application designs in practice

The geometry and service contracts leave room for very different programs. This chapter examines three design decisions in shipped code, then applies the same questions to a document editor. Each can be read independently with the kit’s example sources or a link map beside the book.

### A table and the code that reads it

Open `examples/fardata.c` alongside `examples/levels.c` and `examples/fardata_far.c`. The demonstration has a 4 KiB initialized table and a 2 KiB history area cleared at load. Its test examines widely separated sentinel values, tests both ends of the zero-filled area, then writes and reads the history. These are three different checks. A correct first sentinel proves little about alignment at a subsequent page or the boundary at which the loader stopped copying and started zeroing.

The program gets the segment descriptor, prepares and opens a view in the DATA zone, and calls a routine in a separate CODE zone while the view remains open. Inspect the addresses in the map. This arrangement would fail as a design if both operations needed the same physical window at the same time. Two independent logical zones make it possible to call the far routine without invalidating a pointer to the currently visible data. The example is a good model for a font compositor whose glyph array should stay near a large operation, and a poor model for retaining a window pointer indefinitely in a document record. Retain the segment identity and offset for that.

### A mouse with two resolutions

In `examples/gfx_mouse.c`, a mouse moves over a 512 × 212 logical work area. The pointer draws at that x in the 512-column display. In the 256-column mode the program divides x by two. Keeping the input model in the larger coordinate space preserves position across a mode switch. Repeatedly rescaling the stored x between the two modes would lose the low bit on every trip to the smaller display.

A mode change also takes the pointer tables out of service. The example selects the mode, redraws its background and title, enables the display and shows the pointer again. The geometric transformation and the reconstruction of transient device state solve different problems. In an editor, store the cursor in document coordinates. Derive both mouse hit testing and the picture you show from the current scale and viewport origin.

@plate displays

### A player with a responsive front panel

The SNTracker applications in the OS checkout keep the user interface, file interpretation and time-critical delivery in different parts of the program. See `UserSoftware/SNTracker/sntview.c` and `sntview_tick.c` with their Makefile. When studying the split, trace a callback all the way through its library calls. Moving an entry point to permanent code does little good if it reads a constant table hidden by an overlay. Use the placement report to follow the complete closure.

Give the service routine a chance between expensive foreground operations. If the UI needs to redraw a song list, draw a bounded group of rows, return to service, then continue. Time the largest group with a cold source. The displayed order and row are observations of the player. Retain the selection and scroll position separately so that refreshing playback status cannot inadvertently move the user’s selection.

### A resource editor’s Save command

Consider an editor with a list of names, an editable field and a preview that may still be streaming an image. Keep the project container live, store the selected key in document state and borrow a descriptor for the duration of the preview. A row number makes an unsafe persistent selection because inserting another name changes the sorted catalog. An active view pointer makes an unsafe preview identity because showing the next strip ends its lifetime.

On acceptance of a renamed item, first copy the edit buffer and validate its length and uniqueness. Finish the old preview, mutate the working catalog, then check the container flush and any final close. A redraw may fail after a successful save. Report the storage outcome separately and retain enough model data to reconstruct the list. Conversely a new label visible on the screen is no evidence that the selecting header reached the card. Exercise these two failures independently when testing the editor.

# 17 | Installing, running and examining an executable

A good issue report for “it never started” includes the last boundary known to work. A packer can validate the geometry of an EXE without proving that there is enough free memory to run it. The loader can launch it successfully without proving that the program found the expected card file. Record one observation on each side of the suspected boundary.

### Launch from the intended namespace

Keep the deployment image, packed EXE, map and host commands together. Install a card executable under `/fs` and use an absolute path for a first test. The shell and the monitor implement different command lines. In the monitor use `X /fs/ARGVIEW.EXE north`. The monitor splits off the path and sends the rest as a raw tail. In a parent process use the SDK `run` call and interpret the child status separately from a refusal. A freshly launched child inherits a current-directory identity and gets fresh standard console bindings. It cannot depend on the caller’s open FILE stream.

The bootstrap establishes writable common memory before it uses a conventional stack. It starts resident services using the ROM recovery store, then the configured launcher normally starts `/system/shell.exe`. A load failure selects `/system/monitor.exe` for recovery. A successful fallback exit retries the configured program. A required driver failing initialization is an earlier boundary. Editing an application on the card will not repair a driver needed before the shell exists.

### Reproduce the run on a host

The kit supplies `tools/exerun.py`. Point it at a Zephyr-80 MAME executable, its matching plugin directory, a built flash image, a private run directory, a card staging directory and the EXE. Its run directory must be writable. Use a private card copy for a program that changes files. This is one host-side invocation for the chapter 2 program, with paths supplied by the developer’s installation.

~~~sh
python3 "$KOS_SDK_ROOT/tools/exerun.py" \
  --mame "$MAME" --plugins "$MAME_PLUGINS" --flash "$FLASH" \
  --rundir "$RUN_DIR" --card "$CARD_DIR" \
  --exe build/user/argview.exe --args north --exit
~~~

Compare the child output and the return to the shell. An emulator reaching its time limit, a child printing its last line, and an observed normal exit are separate results. When debugging, use the checkout’s supported MAME debugger options and a map from the identical build. With `KOS_MAME_ARGS=-debug` and a matching breakpoint configuration, resolve the symbol in its mapped context. Two CODE segments linked for the same window can have the same instruction address. Inspect the active segment and return path when a breakpoint seems to fire in the wrong function.

### Use the monitor as a process

The monitor’s `?` lists commands, `R` reports state, `D address length` dumps the current caller map, `X` starts a program and `Q` exits. Numeric arguments are hexadecimal. The monitor prints a BSS scratch address. Dump a byte there, change it with `M address value` and dump it again to check the interpretation of a session. The monitor is a running program with its own map. A dump of 4000h after a child returns shows what the monitor currently maps there.

Diagnostic memory reads admit 0000h–DFFFh. Writes admit 0100h–DFFFh. Port commands `I` and `O` use admitted 8-bit ports from 10h upward. A successful port access has no built-in evidence that the expected device acknowledged it. Reading a device can change device state. Use typed status calls where available. `B` requests a controller reboot. An RT conflict can refuse it, and a returning reset attempt reports failure.

### On the physical board

For an application update, copy the validated EXE and its assets to the mounted card and run against the intended system image. When changing the system itself, keep the 512 KiB flash image, its SHA-256 and the exact matching symbol files. Flash and verify by the procedure for the installed board. Capture the early SIO-B serial output at 115200 8N1 as well as the normal console. Record the first absent or unexpected message, the installed board revision, media and device set.

Compare the same output with the emulator. Agreement on argument parsing and file contents is a useful functional result. Audio timing, card stalls, electrical I/O and display synchronization still depend on the actual target. Keep observed maxima with the workload that produced them.

# 18 | Limits, failures and recovery

“Out of memory” has at least four practical meanings here. A linked image can run out of permanent addresses. An object can run out of physical backing. A view can run out of descriptor rows. A perfectly good buffer can extend beyond the logical interval admitted for a particular operation. Adding a page to the wrong budget leaves all four symptoms unchanged.

### Working limits for this edition

| Resource | Current boundary | Consequence for design |
| --- | --- | --- |
| Logical page and working image | 8 KiB pages, seven home pages below E000h | Budget a permanent stack including interrupt and nested call use |
| Named zones | Four disjoint runs within pages 1–6 | Simultaneous code and data need compatible zones |
| EXE segments | Eight rows, up to 128 rounded backing pages in the container | Actual free backing and slots can stop a smaller program |
| Prepared views and activations | Sixteen descriptors and sixteen levels | Closing an active view restores mapping. Releasing a descriptor recovers its slot |
| Process chain | Four process slots | A nested synchronous launch still occupies its parent’s slot |
| Card provider | Two open files and one directory | Serialized asset access can release scarce physical contexts |
| VFS | Twelve shared handle rows | Names and handles also consume other tables |
| Buffered stdio | Four stream slots, 512-byte buffers | Assess both stream and underlying provider availability |
| IPC transfer | Up to 4,096 descriptor bytes per transfer | Check the complete mapped range and loop for larger objects |
| TUI | Four saved windows, eight nested batches | A modal save area is a separate bounded resource |

### Work backwards from the evidence

**A cold function fails only when called from a notification.** Identify its code, constants, state and every indirect callee in the map. Deferred delivery can interrupt a different mapping. A far veneer inside the handler invalidates its residency contract. Keep the complete closure permanent, or change the handler to record a small amount of work for the foreground.

**A large image fails near a round address.** Print the file offset, requested count and actual span separately. A view starting 128 bytes into a single page exposes at most 8,064 bytes before its edge. A full page request cannot be assumed to fit. Check arithmetic in a type wide enough for the end position before narrowing it for a target call. Also check that a positive transfer count fits the signed return type.

**The first document opens, the third does not.** Count the working directory references, each live file, the preview’s reader and any pending sound source. Closing one wrapper can leave an independently held underlying handle. Conversely a borrowed handle can be inadvertently closed twice. Log acquisitions and releases by identity in the foreground, then compare the provider’s file limit with the process and stream limits.

**The program returns success but the saved file is short.** Find the earliest unchecked result from a buffered append through final close. A buffer can accept bytes before the card refuses a write. After failure some bytes may already be on the medium. Inspect file length and contents before replaying a whole write. For replacement documents verify the newly written file while the original can still be recovered.

**The display freezes while music continues.** Check whether the foreground is waiting for input or a peripheral acknowledgement. Playback can continue while buffered data lasts. For ZTR inspect the successor-order state and latched error. For PCM observe the underrun count. A music clock that continues ticking tells you little about where the foreground is blocked.

### Make the failure portable

Reduce the test to one resource acquisition and one operation wherever possible. Record SDK version, board, image identity, EXE geometry and device capabilities, and keep a copy of the exact input producing the failure. Report the public return value alongside the operation it belongs to. The same bit pattern can be a successful child status, a negative protocol result or a loader diagnostic in a different context. An address plus its map, a count plus its unit and a result plus its boundary are enough to make most failures intelligible to the next developer.
