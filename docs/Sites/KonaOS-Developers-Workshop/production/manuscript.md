# 1 | Bring a program home

The first thing to get working on a new machine is the trip back to the prompt. A line of text proves that your program reached the console. A second command at the prompt proves something else. The shell has its stack back and can launch another program. We will make that round trip before we ask the Zephyr-80 to draw a pixel.

You need a host with GNU Make, Python 3 and the SDCC 4.5 Z80 toolchain, a KonaOS 0.2.0 SDK, and a card or a compatible Zephyr-80 MAME installation for running the result. If you have the OS checkout, run `make sdk KOS_JOBS=1` there. The extracted kit is under `build/sys/kos-sdk-0.2.0`. A release kit works as well. Work in the companion `workshop` directory or start an empty directory with these two files.

@listing calltag.c

`argv[0]` is the first word you supplied on the command line. On this system the executable name occupies no argument slot. Try the empty command tail too. It exercises a different branch, one that programs ported from desktop C often miss.

~~~make
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,calltag,.,calltag.c,STACK=256))
~~~

Run the following in the program directory. Substitute the absolute path of your extracted kit in the first line. Keep the environment variable set for the later workshops.

~~~sh
export KOS_SDK_ROOT=/absolute/path/to/kos-sdk-0.2.0
make calltag
python3 "$KOS_SDK_ROOT/tools/exepack.py" validate build/user/calltag.exe
python3 "$KOS_SDK_ROOT/tools/exepack.py" dump build/user/calltag.exe
~~~

The rule supplies startup, selects archive members, places them, and packs the linked image. In the dump look for KEX2, format 4, ABI 3 and board 1. The container carries both the bytes to load and the space the program expects to find when it starts. `STACK=256` reserves 256 bytes for this small example. A deeper call tree or a large automatic array changes that budget.

Copy the EXE to the card as `CALLTAG.EXE`. At the KonaOS shell type `/fs/CALLTAG.EXE North`. Look for `Station North ready` and the prompt. Run `/fs/CALLTAG.EXE` again. This time the space where the name used to be disappears too. If you use the monitor, its launch command starts with `X`. Production normally starts the shell.

For the emulator, run the following on the host. The kit stages the named program onto its emulated card and types the command for you. In a multi-program directory, `KOS_RUN` chooses the target. With a standalone emulator binary also supply `KOS_FLASH`, `KOS_OSMAP` and `KOS_MAME_PLUGINS` from the corresponding system build.

~~~sh
make run KOS_RUN=calltag KOS_MAME=/absolute/path/to/bundle KOS_RUN_ARGS=North
~~~

### What the shell waited for

The shell asks KonaOS to execute a file. The loader validates the layout, supplies seven primary pages, clears the declared BSS and arranges a permanent stack. At entry, HL points to the counted startup block at 0080h. The application starts at 0100h plus its entry offset. SDK startup copies the argument tail, prepares segment support and calls C. Returning from `main` delivers a status through EXIT and the suspended shell resumes.

A child inherits a copy of its current directory. It gets its own standard console bindings where resources permit. A parent that has opened a file must pass the child a name or data by a supported interface. Passing the decimal handle on the command line merely passes a number in another process’s namespace.

> **At the bench** Change only the greeting and rebuild the application. The OS image need never change for this experiment. Keep an EXE, its map and the corresponding ROM together when you record a fault.

# 2 | Read 256 bytes you can account for

Our next program gives a file a fingerprint you can check with pencil and paper. Take its first 256 bytes. Put each byte in one of sixteen bins according to its upper four bits. Hexadecimal 2Fh and 20h belong to the same bin. On the supplied `RAMP.BIN`, which contains 00h through FFh in order, each bin must finish at sixteen.

@listing sample.c

`sample.h` sets `SAMPLE_SIZE` to 256 and declares the function. The caller owns the array. The return value records exactly how many bytes in it belong to the file. This small choice pays off twice. A two-byte file needs no special padding scheme, and a byte of value zero is ordinary data. The loop reads items of size one, so an item count is also a byte count. It consumes a positive short read and stops on zero progress or a reported error. Close is checked while the function can still report a failure.

@listing nibbles.c

The histogram uses sixteen **16-bit counters**. An all-zero sample puts 256 in one bin. Eight-bit counters would display zero for the most lopsided file possible. The arrays are static, so the loader’s BSS clearing supplies the initial zeroes without taking space on the stack. Assign initial values to writable globals at runtime. The SDK startup has no general copy step for initialized writable globals and the packer rejects the corresponding SDCC areas.

~~~sh
make nibbles
make run KOS_RUN=nibbles KOS_MAME=/absolute/path/to/bundle \
  KOS_ASSETS=RAMP.BIN KOS_RUN_ARGS=/fs/RAMP.BIN
~~~

On the board copy the EXE and fixture to the card, then type `/fs/NIBBLES.EXE /fs/RAMP.BIN`. Try an empty file and a missing file. The former yields sixteen zeroes. The latter prints `sample failed`. As a further test, make a 257-byte file whose last byte differs from the first 256. Its report must agree with the report for the prefix.

### Two positions in one file

`/system` names the read-only recovery store. `/fs` selects the external filesystem. Relative names resolve from the process CWD before routing to a provider. Use explicit paths while learning. Later, accepting a relative path makes a tool pleasant to use from a directory full of assets.

A buffered stream can fetch 512 bytes to satisfy a one-byte read. The underlying handle has advanced past the entire refill while the stream’s logical position has advanced by one. Seeking the raw handle behind the stream’s back splits those two stories apart. Choose one owner for position. A random-access decoder can use a reader with absolute offsets, but the handle and stdio reader adapters still seek their borrowed source. Give concurrent consumers separate backing where practical, or serialize their operations.

Output has the reverse problem. `fwrite` can report items accepted into a buffer before the provider has received them. Check `fflush` and `fclose` explicitly. A failed push can follow a successful prefix. Repeating the entire batch can duplicate bytes, including through a later close that attempts another flush. For a file the reader cannot afford to lose, write a separate candidate, reopen it, check its contents, and preserve the original until replacement succeeds. This is a recovery strategy. It confers no atomic-replacement guarantee on the provider.

### Why a third file can fail

Four stdio slots live in a process. Twelve VFS handle rows serve the entire system, including suspended parents. The external IOC-FAT provider has two file instances and one directory instance. These are independent limits. A music player holding a song and a log can run out at its third card open even when stdio can still allocate a slot. A useful experiment is to close the log and retry the same path. Changing the buffer size cannot release a provider instance.

For directory traversal, retain the directory descriptor or namespace cookie and the caller-owned result array across calls. Consume only entries returned this time. Copy a name before reusing the result buffer. A zero count ends the loop. On some providers a failure after partial enumeration can look like early completion, so a backup program needs a stronger completeness check than a listing tool.

# 3 | Give the process another window

There are eight 8 KiB windows in the Z80’s 64 KiB logical address space. The machine has 512 KiB each of ROM and SRAM. Which byte the CPU sees depends on the page displayed in a window at that instant. In the ordinary process map, seven windows have primary backing and the eighth is common. The common region carries the machinery that remains reachable while mappings change. Application code occupies part of the lower seven, along with its constants, scratch, stack and writable state.

Suppose two instruments each need a conversion routine at 8000h. You can give those routines separate physical storage and arrange for each to appear at 8000h on demand. But a return address at 8017h now has a problem. It names a location without identifying *which routine’s page* should occupy it. KonaOS CODE activations remember the preceding mapping. Returning through the permanent crossing machinery restores it before execution continues.

@plate windows

### Keep the long-lived name

An XMEM handle names storage. An offset names a byte within it. Neither requires that the byte be visible to the CPU right now. Use `xread` and `xwrite` for small copies, check the returned byte count, and remember the object’s logical length yourself. Allocations are rounded to pages and freshly allocated bytes have unspecified values. When checking a proposed extent, verify `offset <= size` first, then `length <= size - offset`. A test that adds length to offset first can wrap.

A prepared view describes an admissible mapping into a particular DATA zone. Opening it makes the data visible. Another view in the same zone can cover it. Closing the top view restores its predecessor. The C pointer is usable while the intended mapping is on top. Save the handle and offset when you need to find the bytes tomorrow.

### Workshop · the row at 4000h

The `window` target reserves page 2 for data and page 4 for code. The build generates `zones.h`. Use its identifiers. Link `fold.c` into `calc@exec`, and give the declaration and definition of `sum_row` the same `__banked` convention. The code can sum the row while the DATA view is open because the two zones are disjoint.

@listing fold.c
@listing window.c

~~~make
$(eval $(call exe_program,window,.,window.c fold.c,STACK=512,\
  ZONES=work=2+1:exec=4+1/code,OVERLAYS=calc@exec,PLACE=fold.c=calc))
~~~

Build `make window` and run `/fs/WINDOW.EXE`. The sum of zero through fifteen is 120. Now read `build/user/window/place/placement.txt`. In this build it places 38 bytes of `fold.rel` in the CODE zone at 8000h and reserves DE00h–DFFFh for the stack. Those are results for this program. The sizes will move as you edit it.

### Placement decisions that survive the next edit

Start permanent. Add a zone when the report shows a reason. Moving code into an overlay costs you its zone in the home layout even when the overlay is idle. Each zone occupies a disjoint run of pages 1–6. At most four zones are encoded. Pin the stack, entry and low marshalling records outside them. A bound DATA segment supplies a table at a known logical base. An unbound DATA segment supplies a loader-owned object for offset reads. The `blob` accessor numbers unbound DATA objects from one. Leave loader objects to process exit.

Direct call relocations tell the placer a good deal about who uses whom. A callback hidden in a table is a weaker clue. Inspect the pointer-member declarations and the generated map when adding callbacks. An event handler’s permanent closure includes its helpers, constants and mutable state. The event handler cannot enter a CODE veneer. Test the handler with the foreground overlay active. Testing only in the home map misses precisely the failure this rule prevents.

# 4 | Put the count under a cursor

A console line is cheap until you want to change yesterday’s line. Our histogram now needs a selected band and a count that changes under the arrow keys. Keep the selection in an ordinary variable. The program can reconstruct every visible cell from that variable and the sixteen counters. That property is worth more than any particular choice of widget.

The `ledger` target links `LIBS=tui`. It uses the same `sample_file` as the command-line program. Copy `LEDGER.EXE` and `RAMP.BIN` to the card and run `/fs/LEDGER.EXE /fs/RAMP.BIN`. The top line shows one band and its count. Left and Right change bands within 0 through F. Escape returns to the shell. To see the count change too, choose a file whose first 256 bytes are mostly printable text.

@listing ledger.c

@plate ledger

The spaces at the right of the value belong to the display. Imagine replacing 256 with 1 in a three-cell field. A renderer that writes only the new digit leaves two old digits behind. Here the field width and trailing spaces make each version cover the preceding one. A narrow terminal may clip the instruction line. In a larger program, query `tui_get_size` and choose the short label before drawing.

`tui_begin` and `tui_end` group changes into a transaction. Cells and dirty spans live in application memory. At the outermost end, the transport may invert a span through semantic RENDER on video, or send positioned character runs to an ANSI console. Both paths serve the same cell model. If an outer end fails, the depth has already decreased. Redraw or flush the pending cells. Calling end once more can unbalance the transaction. Avoid writing independent console text while TUI owns the screen.

### A dialog you can put away

For a confirmation dialog, retain the selected item in application state. Choose a rectangle inside the current grid, size a separate save buffer with `tui_saved_size`, and save the underlying cells in the current coordinate system. Push a window at the dialog’s **absolute** screen rectangle. Draw the frame and its child labels using **local** coordinates. Pop the window before restoring the saved rectangle in its original coordinate system, then flush. Restore cursor and style separately. A background change to the document can make the saved pixels stale. Repaint from the document when that happens.

For a short bounded interaction, link `LIBS=tui_widgets:tui` and use `tui_confirm` or `tui_input_run`. The latter edits a caller-owned buffer and distinguishes Enter, Escape and error. Preserve an original copy if cancelling must undo changes to that buffer. The library has four saved-window slots and eight transaction levels. In a music browser, use polling in the main loop so a long wait for a choice still leaves time to service playback. A blocking `tui_getkey` can keep waiting through an input failure. `tui_key_pending` exposes negative keyboard errors to callers that need a recovery path.

# 5 | Make the bytes visible

Two files can have identical histograms and quite different contents. Reverse `RAMP.BIN`. The sixteen counts stay exactly the same. To show the difference, keep each sample in its original position and paint it as a tile. Each group of sixteen bytes forms a row. The upper nibble selects a palette entry. On the ramp each row has a single index. Reversing the file reverses their order.

@listing swatch.c

`make swatch` links libgfx. Run `/fs/SWATCH.EXE /fs/RAMP.BIN` with a compatible VIDEO service. Press a key to leave the picture. This listing deliberately reads and closes the file before taking the display. An open or read failure therefore leaves the shell available. The start of a graphics session grants exclusive access. Always set the mode after opening, even on a second visit. Library mode metadata can survive a close.

Follow byte 31 through the arithmetic. Its column is 15, its row is 1, its upper nibble on the ramp is 1. Its rectangle starts at (466,22) and covers 28 by 10 pixels. The two-pixel horizontal gutter tells you where one tile ends even if its neighbour uses the same colour. Changing the origin is safe while the final rectangle stays inside 512 by 212. Width and height count pixels. The second pair of arguments to `gfx_line` names an endpoint instead.

@plate swatch

### Submit, wait, present

`gfx_begin` opens a batch. `gfx_end` at the outermost level submits queued work. `gfx_wait` waits for work already submitted. This distinction matters when reusing a source or displaying a completed page. Mode setup leaves output disabled. SWATCH draws the complete page before calling `gfx_display_enable(1)`. A black screen with successful draw results is a reason to check that call. A wait issued inside an unflushed batch can return while your drawing is still in the CPU queue. For a page flip, draw to the hidden page’s rows, submit, wait for completion, wait for vblank where appropriate, then select the finished page with `gfx_show_page`.

@plate vram

Each full screen row occupies 256 packed bytes in all four supported modes. In 512-column palette mode two pixels share a byte. In the three 256-column modes a pixel occupies a byte. Thus one 212-line picture uses 54,272 bytes before its header. Keeping a full copy in primary memory would leave little room for the program itself. Stream an image strip at a time or use an XMEM source. Allocate VRAM scanlines on paper first. The visible pages, a font atlas, the pointer tables and an upload in progress all share the device.

### Feed a picture by scanline

Consider a full-width KIMG with 212 rows. A service budget of four rows means each complete step supplies 1,024 packed bytes. Begin an upload to the hidden page at y=256 for a 212-row rectangle. Read four rows into a permanent buffer, check the exact byte count, then pass them to `gfx_upload_write`. Its success result counts bytes. Advance the source offset only by bytes you have admitted. After 53 successful steps there should be 54,272 bytes on the device. Check `gfx_upload_end`, complete the pending work and show page 1. That arithmetic is independent of the speed of the source.

If the read for step 53 fails, the hidden page already contains 208 new rows. End the upload to retire its state and keep the preceding complete page on display. A real-time application may want to do other work between steps, but a live upload still owns the VRAM address sequence. A particularly simple alternative is one four-row upload per step. The extra setup buys a clean boundary at which other rendering can run. Measure it with the target transport before deciding which version to keep.

### When the neighbouring pixel changes colour

YJK stores chroma across a group of four pixels. In YJK+YAE a pixel may select a palette colour and still contribute three low bits to the group’s chroma. A menu drawn by overwriting whole bytes can discolour the edge just outside its border. Use the YAE-aware primitives. For a saved-under menu from x=13 through x=26, save x=12 through x=27, then restore those complete groups. Pure YJK suits host-prepared pictures. Choose 512-column palette mode for dense instruments and text, or YAE for a palette interface over a photograph.

A KIMG starts with a 16-byte header followed by optional RGB triples and packed pixels. Validate magic, mode, dimensions, palette count and payload length before streaming. A strip upload has a lifetime from `gfx_upload_begin` through writes to `gfx_upload_end`. Complete it before another operation changes the VRAM address. The compressed upload helper expects valid, bounded input. Validate assets on the host. For conversion, judge a test crop containing coloured edges and small type at actual display size. An average error across a photograph can conceal a very legible fringe on a caption.

# 6 | Give the instrument a clock

If a cursor moves one cell per pass through the main loop, adding a disk read slows down the cursor. The loop has accidentally become a clock. Keep time and work separate. Read the monotonic TIMER counter, subtract an earlier reading in the same unsigned width, and decide how many periods have elapsed. Advance the earlier reading by whole periods. Resetting it to the latest sample on every update throws away the fraction left over, so small delays accumulate as drift.

A TIMER count represents 25.6 microseconds. A thousand counts span 25.6 milliseconds. For example, suppose your update period is 100 counts and your previous boundary was 4200. A reading of 4435 makes two updates due and leaves 35 counts toward the next one. Set the boundary to 4400. Unsigned subtraction also handles a wrap between successive readings when the elapsed interval fits the counter. Keep the interval bounded and attend to the width of intermediate multiplications when converting it to other units.

### Three ways to meet a deadline

Polling works well while the foreground is always free to check the clock. For periodic work during normal application execution, bind TIMER, install a permanent callback using `notify`, then arm `timer_event` with a period in counts. It can deliver an accumulated count and a missed value. Inspect both when accounting for late service. The callback runs on the permanent process stack at a delivery boundary. It can interrupt a foreground operation with partially updated application state. A `volatile` declaration alone cannot make a two-byte counter exchange atomic on a Z80.

For an indicator that merely needs a repaint, let the callback set a single-byte dirty flag. Let the foreground clear the flag before it redraws. Another event during the redraw will then request another pass. Losing the distinction between two coalesced flashes is intentional for this design. For musical time use counts and a properly synchronized handoff or tick the specifically supported resident engine. Keep blocking I/O, TUI transactions and CODE overlays out of the handler. Pin the handler source with `PERMANENT=` and inspect the closure. Before releasing anything it can touch, disarm with period zero, unsubscribe with a null handler, and confirm both results. A failure leaves the corresponding dependency live.

A DAC sample deadline is much shorter. PCM uses an NMI path in common memory and a separate IOC clock. The interrupted program can be in the middle of changing maps. The handler must have its code and samples within reach at that instant. Leave device setup and refills to the foreground. Ordinary event callbacks, RST entries and mapped library calls are inappropriate on this path.

### Workshop · four pulses

Build `make pulse` and run `/fs/PULSE.EXE`. Watch for four numbered lines, then the prompt. The interval requested here is 3,906 counts, about a tenth of a second. You can remove the print call and the timer still has the same period. That independence is just what the loop-driven cursor lacked.

@listing pulse.c

Only the foreground writes to the console. The handler’s sole message is “at least one period has elapsed.” If another notification arrives between the test and the clear, both periods lead to one repaint. That is acceptable for this indicator. To count elapsed beats, use the delivered count or the monotonic counter instead of counting repaints. The two-second check catches a silent subscription while TIMER still advances. A stopped clock would require a separate liveness test.

### Spend one input sample

Keyboard input can begin with an Escape byte that is also the prefix of an arrow-key sequence. Let the SDK parser hold that state. Reading from the raw console and the key decoder in the same loop can divide one key between two consumers. A mouse is a different source. Integrate relative motion, clip to the active surface and use the positive event result before acting on cached button transitions. Reading a saved mouse record twice need not represent two presses.

Joystick reports are active-low. After `joy_open` selects a pad, use `joy_read_call` when the distinction between a failed call and an idle value matters. Decode the returned sample with `joy_dirs` or `joy_key` as appropriate to the controller mode. Compare consecutive decoded states if you want one move per press. Reading the held direction every frame gives continuous movement. The idle byte can also mean that no pad is connected.

Serial direct access has its own acquisition. `serial_hold` negotiates ownership and obtains the ports. Do a bounded transfer, inspect the returned count and call `serial_release`. `serial_getc_wait(0)` polls once. The units for a nonzero polling timeout are nominal 10 ms ticks. A timeout does not identify a disconnected cable. An application that also uses the serial console must account for its own use of the same peripheral.

# 7 | Pack a small orchestra

A card file handle is precious. A game might need a title picture, a score and a font at the same time. Put named resources in one KRES container and it can hold all three through a single backing file. Each resource has its own logical length and cursor. Its name is an exact sequence of up to 48 non-NUL bytes. A slash can be part of that name. The filesystem routes the path to the pack. The KRES catalog resolves a key *inside* that file.

Consider the companion `BELLS.KPR`. Its one resource, `BELL.ZTR`, has 583 bytes of music and occupies two 512-byte records. The unwritten tail of the second record is outside the logical resource. A reader given 1024 as the song length would permit reads past the last musical byte. Supply the resource’s true size. On a subrange read, convert the resource-relative offset only once. The adapter owns the translation to a file offset.

@plate pack

### Make an asset you can hear

The score in `bell.csm` has two phrases. The first rises from D to A and settles on E. The second reaches D an octave higher and answers with A. At 60 ticks per second, five ticks per row and six rows per quarter note, each quarter lasts half a second. The four-beat bar has 24 rows. Eight slots per bar give each slot three rows. A ten-tick gate occupies two rows and leaves a row of space before the next slot.

~~~text
pattern arrive = | d4 ~ a4 ~ f4 ~ e4 ~ |;
pattern depart = | d4 ~ f4 a4 d5 ~ a4 ~ |;
~~~

In CSM, a tilde requires silence. An underscore continues a sustained pitch. If a note has already ended, inserting a continuation can make the compiler refuse the score. The role describes when the bell plays. The orchestra associates it with an instrument. The target maps its route to a PSG. Separating these choices makes it possible to change the bell’s envelope without rewriting its notes. The play-once form calls the two sections in order.

The compiled asset and sealed container are supplied, so building the application needs only the SDK. To edit the tune, set `KONA_TREE` to the OS checkout and run these from `workshop`. The score compiler comes from the checkout. The host packer is in the SDK tools directory.

~~~sh
CSMC="$KONA_TREE/UserSoftware/SNTracker/tools/csmc.py"
python3 "$CSMC" --allocation-report bell.csm art/BELL.ZTR
"$KOS_SDK_ROOT/tools/kres" pack art BELLS.KPR
"$KOS_SDK_ROOT/tools/kres" list BELLS.KPR
~~~

Proceed to the pack step only after successful compilation. The compiler can leave an older output in place on error. Our allocation report assigned `bell.strike` to `psg0.tone0`, with one assignment and zero drops. The list shows 583 used bytes and two records. On the target, ZTRCheck gives a further structural check. Host round-trip decoding, target checking and actual playback test different properties. For example the host decoder admits rates up to 1000 Hz, ZTRCheck accepts 1–180 Hz, and song open takes its rate from a 16-bit field without that same admission check. A valid header cannot certify that every later pattern read will succeed.

### Mutable work and sealed distribution

A mutable pack maintains a working catalog. Install the mutation adapter and cache before opening it writable. Resource creation reserves records, writes change payload, and closing a resource and flushing the container publish metadata. An inactive catalog is written before the selecting header changes. Earlier payload writes may already be visible under the old catalog. Dual catalogs therefore give a selection point for metadata while providing no rollback for in-place edits. Preserve a good pack outside the edit operation.

To ship a pack, build a new sealed file from known inputs. Verify structure and compare the names, logical sizes and contents with your input manifest. A checking pass on KRES can discover overlapping extents while knowing nothing about ZTR notes or KIMG palette lengths. Run the format-specific check too. With this SDK, compaction can suppress an iterator failure or treat an unexpected zero-byte read as success. Keep the original through independent verification of a replacement.

### Read an asset larger than the window

For a large picture, stage a bounded piece into an XMEM object in a DATA zone. Establish the load with `kres_xload_begin` and use `kres_xload_show` while progress remains to expose the next bounded piece. Consume the returned bytes while its view is active. After a positive result, consume exactly the returned count and close the activation with `vclose(&x.view)` before stepping again. At the end, call `kres_load_cancel(&x.load)` to release a kept descriptor with no activation open. `KRES_XLOAD_KEEP` retains the descriptor for a final chunk you intend to show. A show request made only after completion opens nothing. This distinction matters if the final strip happens to be exactly the window width.

Give each foreground step a maximum size. On a failed step a prefix of the destination may have changed even while the progress counter still points to the old offset. Publish a strip to your renderer only when it is complete. Before freeing a target object, close its active views and release its prepared descriptors. Before closing the pack, retire every reader borrowing its resources.

# 8 | Conduct the playback

We now have a score, a container and a clock. The remaining question sounds deceptively simple. Who will read the next note? If the function called on the beat must seek the card first, the card controls the tempo. Split the work. The foreground loads the next order into a spare buffer. The tick engine consumes the current one. At the change of order, the successor must already be ready.

@plate tick

The companion player `downbeat.c` uses one foreground loop for both jobs. It polls the time between services, which keeps all accesses serialized and makes the program small enough to study in one sitting. This is a design choice for a two-bar player with no heavy display work. A viewer that draws an entire tracker page in that loop has a different worst pause.

~~~sh
make downbeat
make run KOS_RUN=downbeat KOS_MAME=/absolute/path/to/bundle \
  KOS_ASSETS=BELLS.KPR KOS_RUN_ARGS=/fs/BELLS.KPR
~~~

On a board with SOUND and TIMER, copy both files, then type `/fs/DOWNBEAT.EXE /fs/BELLS.KPR`. Listen for the two phrases. Escape ends playback early. After normal completion or an Escape, expect `finished`. An unreadable pack, missing key, failed acquisition or missed playback budget yields `performance failed`. The order of acquisition and release is visible at the bottom of the listing.

@listing downbeat.c

### Read the loop as a timing contract

`snd_ztr_open` can already read through the borrowed reader. `snd_ztr_prepare` makes the first order resident before `snd_ztr_play` starts consumption. The reader descriptor, resource, container and adapter context remain alive. `snd_ztr_service` tries to prepare a successor. Its return can be zero even when the read failed, which explains the status check immediately afterwards. Our player chooses to stop on the first underrun. A more forgiving player can service the missing order and resume, and should tell the listener about the interruption.

Each call to `snd_tick_ztr` advances at most sixteen ticks. When a large delay accumulates, silently continuing as if just one tick had elapsed changes the music. The loop preserves the fractional period and refuses a backlog larger than sixteen. Timing the service and drawing work gives you a way to decide whether to move ticking to a permanent notification handler. Even then the foreground must refill on time. On a tracker page, redraw the changed cursor or a few rows per pass and give the refill first claim on the next pass.

An SDK-specific detail affects mixing. Keep ZVG and ZTR from ticking simultaneously through `snd_tick` in this edition. A register clobber in the ZVG path can pass an incorrect elapsed count to ZTR. The ZTR mute path also has a channel-cache defect. A successful return from cleanup establishes only what the interface reports. Listen and check the device when silence matters.

### Choose the sound representation

For a button chirp, open SOUND with `snd_open`, check `snd_get_info`, choose direct or batch output, set a manual rate from 1 through 180 and define a simple instrument. Its peak and sustain levels are linear loudness values. `snd_note_for` starts a note of a stated tick duration on an available compatible voice. Advance it with paced `snd_tick` calls. Note-off permits release. Silence cuts the voice. Session ownership is separate from the reservation of individual voices. A noise instrument and a tone instrument require suitable channels. On an SN76489 the third tone can supply the noise clock, coupling two apparently separate parts.

Choose ZVG for a pre-rendered sequence of register writes and waits. Open a reader, prepare the command ring, play, call `snd_service` in foreground and advance with `snd_tick`. Inspect the ZVG status for errors, consumed bytes and underruns. An incomplete command stays at the head until it can be completed. The 256-byte ring leaves a slot empty, and a wait command can represent much more music than a run of writes occupying the same space. An END command marks DONE without automatically muting the hardware. Stop the stream deliberately.

Choose PCM for recorded sound. `snd_pcm_open` checks the source and staging arrangements. Prepare installs the common handler and fills decoded pages. Play acquires and starts RT. Serialize this whole sequence with competing RT users because checking availability is earlier than acquiring the clock. Foreground `snd_pcm_service` feeds the consumer, which advances one sample per NMI. Stop delivery before surrendering staging or the backing reader. Pausing keeps ownership. Stop and close attempt several releases and can discard a secondary error.

At 8,000 samples per second a 256-sample page lasts 32 ms. An eight-page ring with one page reserved holds at most 224 ms of decoded data. That is a capacity calculation for a full usable ring. At two pages of actual fill, a 75 ms foreground operation already exceeds the 64 ms on hand. External staging can expand the ring to twelve pages, at the cost of a caller-owned writable buffer. Measure the longest read plus decode time and leave room for the next UI operation. Never use an average byte rate as your sole deadline test.

### From player to score viewer

At the bench, take the supplied score and sketch a viewer that highlights the sounding row. Suppose a slow redraw falls three rows behind. Drawing all three intermediate highlights wastes the time you need to catch the fourth. Keep two pieces of state per video page: the order and top row the pixels actually represent, and the order and top row now wanted. Paint directly toward the latter. A skip in the displayed cursor is preferable to a skip in the music.

The checkout’s SN-Track viewer makes a useful study here. Its screen has sixteen channel columns in 512 pixels. It borrows the order list and six-byte pattern directory from libsnd, decodes the visible rows separately and prepares the next page while the present one is on screen. There are three owners worth drawing on paper. The player owns the loaded song tables. The view owns its two page descriptions and VRAM allocations. The document borrows a reader and table pointers. Closing the player invalidates the document’s assumptions even if the handle backing the reader remains open.

Try this development sequence. First freeze playback and draw a single order from `snd_ztr_tables` plus the reader. The directory locates pattern streams; it does not contain a fully expanded grid of notes. Decode the rows for the selected channels in foreground. Test a second order without changing the display mode. Then add a timer-driven cursor and deliberately limit each foreground pass to a few rows of work. Service the next musical order before preparing a visual page. Accumulate a late-frame count so that rendering compromises remain visible during testing.

On exit, stop scheduling ticks and confirm disarm and unsubscribe while the handler’s state remains alive. Retire any view or document that borrows song tables before closing the song. Release VIDEO before writing a console diagnostic. When returning to a text interface, initialize its screen again and rebuild from your selection and scroll state. The console restored by VIDEO has no way to infer those values from the pixels of a tracker page.

# 9 | Follow a request across the machine

You can write every program so far without issuing a single RST yourself. There is still a good reason to read one crossing. If a write fails, you want to know whether the request ever reached the device. That determines which state you can trust next.

`bind` resolves a path, returning a process-local number and an object type. A typed wrapper checks that type. `call` then sends the bound provider an operation and a request frame. The nucleus captures the caller’s mapping so that a buffer can be found even after control moves into the provider’s map. The driver knows the device protocol. The application library owns the presentation policy. Adding a new waveform display therefore calls for a new drawing routine in the application, while negotiating who may drive VIDEO belongs at the service boundary.

### Two tests on the way back

At the assembly boundary, A selects an RST 30h service and HL points to its argument record when one is required. The full record must fit in 0100h–1FFFh. Ordinary caller buffers fit in 0100h–DFFFh without wrapping. The gate can lend the low page to the system while the rest of the working map changes. A local struct high on the C stack might have the right field layout and still be in the wrong place. The SDK supplies permanent low scratch for this reason.

On a normal returning syscall the gate preserves BC, DE, IX, IY, caller SP, the map and the saved interrupt state. Carry set reports a gate error in A. With carry clear, HL holds the primary result. For CALL that result is signed. A negative provider status means the crossing took place and the operation reported a failure. Earlier output may already have reached the device. Inspect the returned status before any fields a refused operation could have left unchanged. The C wrappers express errors according to their individual contracts. For instance a failed `fopen` yields a null pointer.

There are two records to distinguish when reading an IPC trace. The 32-byte frame carries a six-byte prefix, 24 bytes of payload and a signed status. Its enclosing 44-byte CALL record also names a buffer, direction and length, embeds the frame at offset 10, and has its own status at offset 42. Zero reserved fields. Match the operation and direction to the bound type. An endpoint number copied from a driver diagnostic cannot substitute for a bound handle.

RST 28h handles a different sort of crossing. A prepared DATA view opens or closes, or a CODE activation enters or leaves its zone. No request goes to a file provider. In the row-sum example, the return restores the home CODE map while leaving the DATA view available until `vclose`. That explains why a debugger needs to record the mapping as well as PC. Two stops at 8000h can be stops in entirely different functions.

### When an EXE becomes a different kind of project

A driver serves a typed object to other processes. It needs a module declaration, dependencies and a place in the system configuration. Its boot, bulk and hot code have different visibility rules during dispatch. A normal program drawing directly through negotiated VIDEO ownership remains an application. It does not need to become a driver to draw quickly.

A personality is a larger departure. Its accepted takeover installs a supplied eight-page arrangement and transfers control without a normal return to the shell. Treat it as a separate machine environment with its own entry and recovery plan. Returning applications should use the ordinary EXE, CODE and DATA facilities in this book. Likewise, a custom `NO_CRT0=1` entry still receives the loader’s HL and permanent stack. It must initialize the runtime features it uses and exit through EXIT. Returning straight into the loader trap reports EFAULT.

# 10 | Diagnose the first broken promise

Start with an observation that narrows the fault. “No sound” leaves every layer in play. “Order zero is READY and order one fails its first read” already rules out the initial namespace lookup, instrument admission and the first prefetch. Choose the earliest point whose output you can check independently. Preserve the actual error there, even if the final exit message is shorter.

| Observation | First measurement | What to try next |
| --- | --- | --- |
| C compiles but the EXE fails to pack | Read the rejected area and placement report | Move writable initial values into startup assignments. Check stack, entry and zones separately. |
| One particular overlay call returns nonsense | Record segment, zone, PC and predecessor | Check both sides of the banked declaration. Check callback tables and live DATA pointers. |
| A known file vanishes after opening two others | Count held card file instances and directory cursors | Close an unneeded file or pack assets as separate resources in one container. |
| An upload looks torn | Record submit, completion and page selection | Complete the hidden page and wait before showing it. Check the atlas and pointer bands. |
| The song breaks up during repaint | Log worst refill and longest uninterrupted draw | Split drawing into strips. Compare the pause with buffered musical time. |
| A short write recurs at the same place | Record requested length, progress and provider result | Preserve the partial candidate. Retry only from a verified position. |

### Measure what the consumer sees

Attach `fmeasure` to a live stdio stream and timer before the experiment. It resets the refill statistics. Read through enough data to force refills, then request `fstats` before closing the stream. The snapshot gives minimum, maximum and integer mean in 25.6 µs counts. With no recorded refill the statistics call returns an error. A cache hit can be fast enough to hide the cost you set out to measure.

`stream_plan` takes a byte rate, a period, a chunk size, measured mean and worst refill, and a safety factor. Its prefetch and utilization estimates use bounded integer arithmetic. Its feasible flag means calculated utilization below 50 percent. A periodic stall can still exhaust a nearly empty ring. Record the time for a whole frame as well as the time inside the storage call. Compare the arrival of the next complete record with the point when the consumer needs it. For a PCM stream, use decoded samples for that comparison.

### From emulator to board

Use the matching program map, ROM and nucleus map with `make run`. `KOS_MAME_ARGS=-debug` enables the debugger and `KOS_BREAK` names symbols for breakpoints. Retain the runner’s displayed 8.3 card names. A malformed executable fails admission before the first user instruction, so inspect its packer dump before setting a breakpoint in `main`. At the production shell, `/system/monitor.exe` opens the recovery monitor. Try `R` for process and interrupt information or `X /fs/WINDOW.EXE` to get a child result. A monitor memory dump shows the monitor’s current caller map.

When moving to a board, start with the same ROM and the same test file. Record their hashes. Match the configured console to the equipment on the bench. Early diagnostics on SIO-B use 115200 8N1 and can appear before the normal display comes up. A required-driver failure can halt startup. A failed boot-program load can instead land in the monitor. Distinguish those cases before investigating an application that may never have run.

Build `calltag` first for a new board, then run `nibbles` with the known ramp. Only after the card path and return to the prompt work, add a device that must be acquired exclusively. For the bell, record whether both phrases played, whether Escape stopped them and whether the shell regained its console. Emulator execution can check the program path. The DAC, wiring, display and audio release on a physical machine require a bench observation of their own.

> **Edition check** All seven EXEs passed SDK validation and ran in Zephyr-80 MAME. CALLTAG greeted North, NIBBLES counted sixteen in each bin, WINDOW summed to 120 and PULSE printed four updates. LEDGER responded to Right, SWATCH displayed the ramp and both exited on Escape. DOWNBEAT reached completion with emulator audio disabled. Physical output remains a bench check.
