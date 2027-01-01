# Application tutorials

Work through these steps in order: build a minimal program, read a file, then
add mapped objects and libraries. Complete C listings below are standalone
translation units. Numbered prose procedures are task exercises; they do not
claim a physical-device result. Follow [development](development.md) for
troubleshooting and [SDK contracts](sdk.md) for reference navigation.

## 1. Build and run a program

Prerequisites: the supported SDCC 4.5 Z80 tools, GNU Make, Python 3 and an
unpacked KonaOS SDK. Obtain the SDK through either path:

- **From a checkout:** run `make sdk KOS_JOBS=1` at the repository root. The kit is written to `build/sys/kos-sdk-1.0.1/`.
- **From a release:** unpack the SDK release archive. Its extracted root is your `KOS_SDK_ROOT`.

Use an absolute `KOS_SDK_ROOT` when working outside the kit's parent directory.
Create a directory containing `hello.c`:

```c
#include "kos.h"

int main(int argc, char **argv)
{
    printf("hello\r\n");
    if (argc > 0) {
        printf("argument=%s\r\n", argv[0]);
    }
    return 0;
}
```

Create `Makefile` in the same directory (the `$(...)` syntax is GNU Make):

```make
KOS_SDK_ROOT ?= ../kos-sdk-1.0.1
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,hello,.,hello.c,STACK=256))
.DEFAULT_GOAL := all
all: hello
```

Run from that directory:

```sh
make KOS_SDK_ROOT=/absolute/path/to/kos-sdk-1.0.1
python3 /absolute/path/to/kos-sdk-1.0.1/tools/exepack.py validate build/user/hello.exe
python3 /absolute/path/to/kos-sdk-1.0.1/tools/exepack.py dump build/user/hello.exe
```

The rule compiles, links, places and packs a format-4, ABI-6, board-1
EXE. Verify those fields in the dump, inspect `build/user/hello/` for its map,
manifest and placement diagnostics, and retain the file hash. A malformed file
must fail validation; validation is admission checking, not execution.

Copy the EXE to a mounted card as `HELLO.EXE` and run `/fs/HELLO.EXE world`
from the KonaOS shell. Expect `hello` and `argument=world`, then return to the
shell. With no argument the second line is absent. SDK startup supplies no
synthetic program-name element. The monitor's equivalent is
`X /fs/HELLO.EXE world`; it is not the production default launcher.

To run in MAME, pass `KOS_RUN_ARGS=world` to `make run` in the program
directory with the same SDK setting. Use the shell-first validation flash
and matching emulator plugin described in
[debugging](development.md#inspect-and-diagnose). Physical execution requires the separate
[board procedure](development.md#board-bring-up).

## 2. Read a file with buffered I/O

Keep the same Makefile and replace the declaration's name/source with `readhead`
and `readhead.c`, and change `all: hello` to `all: readhead`. Save this complete source:

```c
#include "kos.h"

int main(int argc, char **argv)
{
    FILE *input;
    unsigned char bytes[16];
    unsigned int count;
    int failed;
    if (argc != 1) {
        console_puts("usage: readhead PATH\r\n");
        return 1;
    }
    input = fopen(argv[0], "rb");
    if (input == (FILE *)0) {
        console_puts("open failed\r\n");
        return 1;
    }
    count = fread(bytes, 1u, sizeof(bytes), input);
    failed = ferror(input) != 0;
    if (fclose(input) < 0) {
        failed = 1;
    }
    printf("bytes=%u\r\n", count);
    return failed ? 1 : 0;
}
```

Build and validate as in step 1. Copy `build/user/readhead.exe` to a mounted
card as `READHEAD.EXE`. Run `/fs/READHEAD.EXE /system/shell.exe`
against a production image containing the shell. Expect `bytes=16` on a
successful read of that file. An empty file reports zero without implying an
error; a missing file reports `open failed`. The destination array is used only
for its byte count and does not require a NUL terminator. File open requires an
available stream/provider slot. This is a read-only exercise; it does not alter
card content.

For a copy tool, extend this into a loop, use byte-sized items, detect short/zero
progress, check input error and output acceptance, and check explicit flush and
both closes. Do not infer durable storage from `fwrite`'s item count. See
[buffer contracts](../user/sdk/include/klibc/stdio.h) and
[filesystem behavior](filesystem.md).

## 3. Use objects and named zones

Start with an object-copy program. Save this complete source as `object.c`,
using `exe_program,object,.,object.c,STACK=256` in the same Makefile and
changing its final target to `all: object`:

```c
#include "kos.h"

int main(void)
{
    unsigned char value;
    unsigned char result;
    int handle;
    int failed;
    value = 42u;
    result = 0u;
    handle = xalloc(16u, 0u);
    if (handle < 0) {
        return 1;
    }
    failed = xwrite((unsigned int)handle, 0ul, &value, 1u) != 1;
    if (!failed) {
        failed = xread((unsigned int)handle, 0ul, &result, 1u) != 1;
    }
    if (xfree((unsigned int)handle) < 0) {
        failed = 1;
    }
    if (failed || result != value) {
        return 1;
    }
    console_puts("object PASS\r\n");
    return 0;
}
```

Expect `object PASS` after a successful write/read/free. Allocation contents are
undefined before writing; the allocated page capacity may exceed 16 bytes. Keep
your logical size separately and bound every offset/count against it.

Next use the SDK's two placement examples. `fardemo` calls a CODE segment
through a permanent veneer and checks that the previous mapping is restored.
`fardata` opens a bound DATA segment while calling a separate CODE segment.
Both use named zones and loader-prepared views. The `far` names and SDCC's
`__banked` annotation describe the compiler call convention; the
[CODE veneer](../user/sdk/src/vcall.asm) implements it with RST 28h
ENTER/LEAVE operations, not fixed physical banks.

Copy the kit's `examples/` directory to your working area, then run:

```sh
make -C examples KOS_SDK_ROOT=/absolute/path/to/kos-sdk-1.0.1 fardemo fardata
```

Read [the declaration](../user/sdk/examples/Makefile) alongside
[fardata.c](../user/sdk/examples/fardata.c),
[levels.c](../user/sdk/examples/levels.c) and
[fardata_far.c](../user/sdk/examples/fardata_far.c). The declaration names CODE
zone `exec=4+2/code`, DATA zone `lv=2+1`, CODE segment `far@exec` and bound
DATA segment `levels@lv`, with explicit source placement. Inspect generated
`zones.h`, manifests and placement output to associate each id with its zone;
do not hardcode a segment id into a growing application.

Run each copied EXE from the card. `fardemo` checks its CODE-call result and
restoration before `PASS`. `fardata` checks table markers, zeroed BSS, writes
history and calls CODE independently while the DATA view is open. These examples
are demonstrations: some early failure exits rely on process teardown. When
adapting them, track whether preparation/open succeeded and close/free only the
resources actually owned.

For a runtime mapped object, declare a DATA zone, allocate an object, call
`xview` with the generated zone id and check preparation, then `vopen`. Use
`v.ptr` only while this view is topmost in its zone. Close with `vclose`, release
the prepared descriptor with `vfree`, then free the runtime object. If close
fails, retain state and do not treat the pointer as reusable. A prepared closed
view is metadata, not an active mapping. `xfree` refuses an open runtime view;
loader segment objects are exit-owned and cannot be individually freed.

Try an invalid layout in a disposable copy: declare overlapping zones, or put
the stack inside a zone. The build should refuse it and identify the layout
conflict. Do not edit the packer to make it succeed. Exact admission rules live
in [EXE](exe-format.md) and [the zone section](sdk.md#declaring-zones).

## 4. Draw and accept input

In the copied examples directory build `gfx_mouse`, then copy its EXE to the
card. It requires VIDEO and MOUSE services and a compatible display. Left mouse
paints, right changes mode and any key exits. Read
[gfx_mouse.c](../user/sdk/examples/gfx_mouse.c) for the complete translation unit.
When adapting it, check each drawing/input result rather than inheriting its
ignored drawing results as a success guarantee.

For your own drawing task, use the following checklist. It summarizes the
[graphics chapter](gfx-sdk.md); follow that reference first if a step is unclear:

1. Open graphics and check exclusive acquisition; set a mode after every open.
   Set the mode explicitly because local mode metadata survives close/reopen.
2. Plan visible pages, offscreen atlas rows and the pointer's reserved band
   against [graphics layout](gfx-sdk.md). Keep text/atlas/pointer ranges disjoint.
   Use subtraction-based range checks rather than overflowing 16-bit end sums.
3. Batch draws with `gfx_begin`/`gfx_end`; check submission results and use
   `gfx_wait` when completion is required. Queue flush and engine completion
   are different observations. Do not overwrite a source until its documented
   lifetime ends.
4. For an upload, bound dimensions, packed-byte count and every write. Split
   transfers before 16-bit byte counts wrap. If sourcing XMEM, keep its object
   and prepared-view state alive through the upload, and free only after the
   required close/wait sequence. LZ upload expects trusted bounded input; it
   is not a malformed-data validator.
5. Close graphics on each acquired-session exit and report the failing stage.
   A later failure need not roll back earlier drawing.

To view a file, build the [PView application](../UserSoftware/PView/Makefile)
with its stated SDK root, prepare a supported KIMG from a compatible source
using [kimg.py](../tools/kimg.py), and stage the result under an 8.3 card name.
For a headerless 256×212 G7 pixel file containing exactly 54272 bytes, run
these commands from the checkout:

```sh
python3 tools/kimg.py pack frame.raw FRAME.KIM --mode g7 --size 256x212
python3 tools/kimg.py info FRAME.KIM
```

For an ordinary raster image, use `python3 tools/kimg.py convert input.png
FRAME.KIM --mode g7 --size 256x212`; conversion requires Pillow. Copy the KIMG
to the card and run `/fs/PVIEW.EXE /fs/FRAME.KIM`. The viewer needs compatible
VIDEO hardware and a built/staged PVIEW.EXE. Check the
[KIMG contract](../user/sdk/include/kos/kimg.h) and
[viewer source](../UserSoftware/PView/src/pview.c) for admitted modes/geometry
and failure handling. Conversion and viewer hardware execution require their
own inputs and do not follow from compiling this tutorial.

## 5. Build a text interface

Build `tui_demo`, `tui_keys`, `tui_menu`, `tui_dialog` and `tui_mouse` from the
copied SDK examples. The first three use `LIBS=tui`; widgets use `LIBS=tui_widgets:tui`.
Run them on a compatible console. `tui_demo` requires at least 40 columns and
16 rows for its demonstration layout, not as a library minimum. It displays
nested panels and exits on q or ESC. `tui_keys` lets you
observe symbolic keys. `tui_menu` has menus, which the desktop
shows in its bar; without the desktop the library draws them, see [menus](tui-sdk.md).
The dialog/mouse examples add caller-owned form state.

Use [tui_demo.c](../user/sdk/examples/tui_demo.c) as the first task: initialize,
query geometry, reject an undersized surface, push a window, draw using local
coordinates, pop it, flush and process input before shutdown. Then use
[tui_dialog.c](../user/sdk/examples/tui_dialog.c) to keep list selection,
checkbox value and bounded input buffer in caller-owned state. Widgets draw and
modify that state in place; a draw call is not an independent event loop.
Use [tui_mouse.c](../user/sdk/examples/tui_mouse.c) for keyboard/mouse focus and
hit testing rather than assuming a device-event rate.

For a popup, allocate a save buffer using the rectangle's required size, save
before drawing, and restore before freeing the buffer. Keep window/cursor/style
state explicit; region restore alone does not restore all of it. Nest
`tui_begin`/`tui_end` within depth eight and match each pair. `tui_end` decrements
depth before a possible flush failure; do not retry it as if depth were restored.
On a flush error, report the error and preserve logical state for a deliberate
retry/redraw. RENDER commits acknowledged requests incrementally; ANSI may have
emitted bytes before final tracking commit. Neither path promises screen rollback.
Modal helpers have one bounded save buffer and best-effort restore/final flush;
do not nest modal calls or promise restoration after a device error.
See [TUI](tui-sdk.md) and [widget contracts](../user/sdk/include/tui_widgets.h).

## 6. Write a desktop program

This program keeps a list of tasks in a window. KView draws the window, its
widgets and its menu, and handles mouse and keys. The program says what is there
and answers events.

Save as `tasks.c`:

```c
#include "kos.h"
#include "kos/desktop.h"
#include "zones.h"

#define WINDOW 1u
#define MOST 20u    /* tasks */
#define LONGEST 30u /* characters of one */

enum { TASKS = 1, FIELD, ADD };  /* the widgets */
enum { REMOVE = 1, QUIT };       /* the commands of the menu */

static const char menus[] = "\1"
	"Tasks\0" "\3"
	KV_ITEM("\1\0", "\0", KV_CTRL("\4"), "Remove")
	KV_LINE
	KV_ITEM("\2\0", "\0", KV_CTRL("\21"), "Quit");

#define ON (KV_VISIBLE | KV_ENABLED)

/* The records, then their texts. A record says where its text begins. */
static const struct {
	struct kv_widget widgets[3];
	char none, field[LONGEST + 1], add[4];
} block = {
	{
		{TASKS, KV_LIST, KV_ROOT, ON | KV_BORDER,
		 8, 4, KV_RIGHT(8), KV_BOTTOM(24), KV_NO_ROW, 0, 0, 0},
		{FIELD, KV_INPUT, KV_ROOT, ON | KV_FOCUSED,
		 8, KV_BOTTOM(18), KV_RIGHT(80), 12, 0, 1, LONGEST, 0},
		{ADD, KV_BUTTON, KV_ROOT, ON | KV_DEFAULT,
		 KV_RIGHT(72), KV_BOTTOM(20), 64, 15, 0, 1 + LONGEST + 1, 0, 0},
	},
	0, "", "Add"
};

static char task[MOST][LONGEST + 1];
static uint8_t tasks;
static uint16_t selected;

/** KView asks for these rows. Each is a length, then the characters. */
static void send_rows(uint8_t first, uint8_t count)
{
	static uint8_t bytes[MOST * (LONGEST + 1)];
	uint8_t *p = bytes;
	uint8_t i;

	for (i = first; i < first + count; ++i) {
		*p = strlen(task[i]);
		memcpy(p + 1, task[i], *p);
		p += 1 + *p;
	}
	(void)kv_rows(WINDOW, TASKS, first, count, bytes, p - bytes);
}

/** The list has changed: KView forgets its rows and asks again. */
static void show(void)
{
	struct kv_widget w;

	w.count = tasks;
	w.state = selected;
	(void)kv_update(WINDOW, TASKS, KV_COUNT | KV_STATE | KV_FORGET, &w);
}

static void add(void)
{
	if (tasks == MOST) {
		(void)kv_alert("Tasks", "The list is full.", "OK", 0, 0);
		return;
	}
	if (kv_get_text(WINDOW, FIELD, task[tasks], sizeof task[0]) || !task[tasks][0])
		return;
	selected = tasks++;
	(void)kv_text(WINDOW, FIELD, "");
	show();
}

static void remove_selected(void)
{
	uint8_t i;

	if (selected >= tasks) return;
	for (i = selected; i + 1u < tasks; ++i)
		memcpy(task[i], task[i + 1u], sizeof task[0]);
	--tasks;
	if (selected == tasks) selected = tasks ? tasks - 1u : KV_NO_ROW;
	show();
}

int main(void)
{
	struct kv_packet e;
	int rc = kv_connect(ZONE_PAGE);

	if (rc == -KOS_EHELD) return KV_RESTART; /* KView starts it again */
	if (rc) return 1;
	selected = KV_NO_ROW;
	if (kv_create(WINDOW, 60, 30, 320, 140) || kv_title(WINDOW, "Tasks") ||
	    kv_menu(WINDOW, menus, sizeof menus - 1u) ||
	    kv_widgets(WINDOW, &block, sizeof block, 3) || kv_show(WINDOW))
		return 2;
	while ((rc = kv_wait(0, KOS_FOREVER)) > 0) {
		while (kv_event(&e) > 0) {
			switch (e.op) {
			case KV_NEED_ROWS:
				send_rows(e.data.w[2], e.data.b[3]);
				break;
			case KV_WIDGET:
				if (e.data.b[2] == ADD) add();
				else if (e.data.b[2] == TASKS && e.data.b[3] == KV_CHANGED)
					selected = e.data.w[2];
				break;
			case KV_MENU:
				if (e.data.w[1] == QUIT) return 0;
				remove_selected();
				break;
			case KV_CLOSE_REQUEST:
				return 0;
			}
		}
	}
	return rc == -KOS_ESTALE ? 0 : 3; /* the desktop has gone */
}
```

The `Makefile` needs a DATA zone of one page. The library shows the page that it
shares with KView there, only during its own calls:

```make
KOS_SDK_ROOT ?= ../kos-sdk-1.0.1
include $(KOS_SDK_ROOT)/mk/kos.mk
$(eval $(call exe_program,tasks,.,tasks.c,STACK=512,ZONES=page=4+1/data))
.DEFAULT_GOAL := all
all: tasks
```

Run `make`, copy `build/user/tasks.exe` to the folder `apps` of the card, and
choose it in the cup menu under **Applications**. Type a task, press Enter, and
type the next one. Select a line and press Ctrl+D to remove it. Press the right
button on a line: the first menu of a program opens at the pointer too, without
any code for it.

What to notice:

- **Places follow the window.** `KV_RIGHT` and `KV_BOTTOM` count from the edges, so
  the program need not react when the size changes. Try Ctrl+R.
- **KView asks for rows.** It keeps only those of a list that can be seen. After a
  change, `KV_FORGET` makes it ask again. A list of 1000 rows works the same way.
- **The button has `KV_DEFAULT`,** so Enter in the field presses it.
- **Closing is a request.** With unsaved work, ask first with `kv_alert`, or do
  nothing and the window stays.
- **`-KOS_ESTALE`** means that the desktop has ended. Save without asking and end.
- **`-KOS_EHELD`** comes when KView has given the whole screen away for this very
  program. After `KV_RESTART` it starts the program again beside itself.

To make it an APP, with a name and icons, use
[apppack.py](app-sdk.md#build-and-inspect) with `--type kview`. For more, read
the [KView SDK](kview-sdk.md), which has every widget with a picture and an
example, [the calls and their rules](sdk.md#windows-on-the-desktop) and the
[gallery example](../user/sdk/examples/gallery.c), which has every widget and
dialog.

## 7. Load resources and retain ownership

Link `LIBS=kres` and include `kos.h`, `kos/kres.h` and
`kos/kres_konaos.h` in that order. For a read-only asset task, install
`kres_io_konaos_read` with `kres_install`, open the container, look up a named
resource with `kres_get`, read bounded chunks and close resource before container.
Keep context addresses stable through close. Use `kres_verify` when integrity
checking is part of the task; a successful open does not prove all payload bytes.
A reader made with `kos_reader_from_kres` borrows that live resource and
container. Do not close either while audio or another reader client still uses it.

For progressive loading, create a load descriptor and call `kres_load_step` with
a bounded positive budget. Track returned progress; on failure destination bytes
may have changed even when progress is not reported. Cancel before discarding
an unfinished descriptor.

For XMEM, allocate the destination object and declare a DATA zone. To keep the
last prepared view after loading:

1. Call `kres_xload_begin` with `KRES_XLOAD_KEEP` and check its result.
2. Call `kres_load_step(&x.load, budget)` with a positive bounded budget until
   the requested data is loaded, checking each result. Each step closes its
   active view; KEEP retains the final prepared descriptor after completion.
3. To inspect that final window, call `vopen(&x.view)` explicitly and check the
   result. Use only bytes covered by that view, then call `vclose(&x.view)`.
   The object can span several windows; the retained view covers only its
   prepared range.
4. Call `kres_load_cancel(&x.load)` to release the kept descriptor, with no
   activation still open. Then free the destination object when no other
   consumer needs it.

To consume each chunk while loading, use `kres_xload_show` instead of a plain
step. It performs a step and, when the result is positive, opens that step's
view and returns a pointer to its first delivered byte. Consume those bytes
and close the activation before another step or cancellation. KEEP is needed
to show the final chunk because normal completion otherwise releases the
prepared descriptor. Calling show after a load has already completed returns
zero and opens nothing.

`kres_xget` is the whole-resource helper; check capacity and offsets against
the [adapter interface](../user/sdk/include/kos/kres_konaos.h).

For writable assets install the mutation adapter/cache with `kres_install_mut`
before opening writable containers. Write payload, update resource metadata,
close resource, flush container and check final close. Payload writes are in
place; a metadata flush is not rollback of earlier bytes. Keep an independent
backup for a mutation/compaction exercise. Compaction has documented failure
limits, including suppressed iterator failures and zero-short-read behavior;
use [KRES recovery constraints](kres-sdk.md#partial-effects-and-recovery)
before trusting a replacement file. Host CLI syntax and packaging are separate
from the target API and belong with [the host utility](../tools/kres/main.c).

## 8. Play one audio stream

Link `LIBS=snd` (and `kres` only for a KRES reader). The
[audio reference](snd-sdk.md) and [snd.h](../user/sdk/include/kos/snd.h) define
session, tick, reader and PCM lifetimes. This is a procedure for an application
with supplied valid audio data and hardware, not a self-contained score listing.

For a manual-note exercise, acquire `snd_open`, select output/rate, define a
valid instrument, start one permitted tone voice, advance the tick engine from
a measured timer and stop/silence before closing. Use only a rate admitted by
`snd_set_rate` and check instrument/note admission. Calling ticks in an unpaced
busy loop does not establish musical timing.

For ZTR: open a backing file/resource, construct its `kos_reader_t`, open the
sound session, call `snd_ztr_open`, prepare, then play. Opening may read through
the borrowed reader, and preparation makes the initial order ready before tick
delivery begins. Keep reader context,
backing handle/resource/container and tick closure alive. In foreground work,
service refills with `snd_ztr_service`; pass accumulated elapsed ticks to
`snd_tick_ztr` for a ZTR-only path, or the matching general engine path where
required. Observe status/error/underrun, do not infer completion from one
successful refill. For ZVG use its open/prepare/play sequence, `snd_service`
and `snd_tick`. Preparation fills the command ring before ticks start consuming
it; foreground service must replenish it during playback. Keep this exercise single-stream: mixed ZTR/ZVG catch-up has
source-observed limitations described in the reference.

On exit/error disable tick delivery before closing the source it can access,
stop the song, remove timer notification, close the stream/song, close sound,
then release reader backing resources. This keeps callbacks away from released
state and leaves the source available until the player has finished using it. Check each status-returning step; void
close and ignored cleanup branches do not certify hardware silence. Choose ring
capacity from rate and worst foreground pause, including file/UI work and record
boundaries. A buffer byte count alone does not establish uninterrupted duration.

For PCM, serialize against competing RT users throughout open and prepare,
including common staging writes. `snd_pcm_open` queries RT ownership when using
common staging; it does not acquire the clock. `snd_pcm_prepare` installs the
common handler and fills data; `snd_pcm_play` then acquires/starts RT. Let play
perform that acquisition after preparation so the NMI handler and sample data
are ready before the clock can trigger them. Use a bounded caller buffer, service
refills and observe status. Keep tick/RT code and data resident. Stop delivery before releasing
staging or reader state; route/clock cleanup is best effort. Do not run competing
RT owners to test ordinary playback.

## 9. Follow complete consumer workflows

For a read-only tracker viewer, follow
[SNTracker UI](sntrack-ui.md) and inspect
[sntview.c](../UserSoftware/SNTracker/sntview.c). It borrows loaded song tables
and a reader, draws incrementally and disables ticking before releasing their
backing source. Treat partial drawing and final cleanup separately from successful
song admission; this is not an editor.

For authored data use the complete score in [CSM language](csm-language.md),
compile with the SNTracker tools and check the result with the target
[ZTRCheck application](../UserSoftware/ZTRCheck/Makefile). Keep the original score,
output, invocation and result together. Distinguish frontend range admission,
host round-trip decoding, target checker limits and actual song-open admission:
[ZTR](ZTR-Format.md) explains their rate differences. A compiler success is not
proof of playback or a universal rate guarantee. Later consumer/tool guidance
must retain these ownership and validation distinctions.
