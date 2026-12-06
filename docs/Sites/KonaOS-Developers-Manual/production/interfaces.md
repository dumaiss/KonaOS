# 12 | Text surfaces and interaction

A terminal can remember the marks you have sent it. It cannot hand your program a reliable copy of the rectangle beneath a dialog. The KonaOS text library keeps that rectangle in the application. Each cell has a glyph and an attribute. Work that changes cells, work that changes the application document, and work that makes a terminal catch up can therefore be scheduled separately.

### Choose a surface before link time

Link `LIBS=tui` for the core. Select `LIBS=tui_widgets:tui` for controls and modal helpers. The ordinary surface accommodates 85 × 26 cells. The large-grid library choice (`TUI_GRID=128x35`) accommodates 128 × 35. Call `tui_init`, then `tui_get_size`. Use the returned dimensions when laying out a screen. The linked capacity, the console’s capabilities and the active window each constrain a different part of the problem.

There is a real price for those columns. At 85 × 26 the 2,210 glyph bytes alone exceed a 2 KiB buffer. Packed nibbles for attributes take at least another 1,105 bytes before row padding, dirty maps and scratch. Dropping a button from a form saves very little of that cost. Choosing a smaller surface can save permanent memory across the entire application.

### The cursor belongs to a window

A window selects a clipped rectangle on the surface. Its origin becomes the origin for drawing. Construct a pushed rectangle in screen coordinates, even when composing a panel inside another panel. Push saves the enclosing rectangle. Pop reinstates it and homes the cursor. Neither operation saves the cells, the selection or the previous style. There are four stack entries.

A text stream interprets backspace, tab, line feed and carriage return. A literal cell run is appropriate for displaying names or file bytes whose contents might include those control codes. The window clips output. For a file viewer, compute the visible slice of each line yourself and decide when to scroll. The text engine supplies neither automatic wrapping to the next line nor an implicit scrolling policy. The present surface resolves semantic styles to normal and reverse. Code that chooses a raw attribute also needs to account for the separately retained semantic style.

### Present a change once

The following foreground helper assumes a live surface. It pairs every begin with an end even when drawing fails. The caller can preserve its underlying selection and decide whether to retry the display.

~~~c
#include "tui.h"

static int show_position(const char *label)
{
    int draw, submit;
    tui_begin();
    draw = tui_puts_xy(0, 0, label);
    submit = tui_end();
    return draw < 0 ? draw : submit;
}
~~~

Text calls such as `tui_puts_xy` update the logical surface. An explicit flush or the outermost end sends pending changes to the terminal. A nested control can start a batch inside its caller’s batch, up to eight unmatched begins. Begin silently saturates. A ninth begin followed by a ninth end destroys the intended pairing. An explicit flush can send output inside a batch. A failed outer end has already reduced the depth. Retry the flush or reconstruct the affected rows.

There are two output paths. On a console that supports semantic RENDER requests, an exact acknowledgement commits the cells in that request. The next request can still fail. On an ANSI terminal the library positions dirty runs, sets attributes, writes glyphs and parks the cursor. It commits tracking after the final successful flush. A visible prefix can reach the terminal before failure. ENOTSUP on semantic rendering selects ANSI and schedules repaint when needed. Direct console printing behind an active surface bypasses its model. Put diagnostics in a status row or shut down the TUI before printing them.

### Selection, edit buffers and modal state

A listbox operates on caller-owned items and adjusts the visible top and selection while drawing. The application decides what Up, Page Down or Enter means. The menu helper returns an item ID. IDs need to stay meaningful if the array is reordered. An input control edits the supplied buffer as it goes. Escape returns zero from `tui_input_run` and leaves the edits there. To implement a genuine Cancel button, edit a temporary copy and assign it to the document only on acceptance.

A modal overlay saves glyph/attribute pairs. Retain a matching clipped rectangle and adequate distinct storage for `tui_save` and `tui_restore`. The widget library shares a single 60 × 16 modal save area. Nesting a second modal while the first owns that area is unsupported. If the document changes under an overlay, restoring the saved cells reconstructs an obsolete picture. Repaint the model when the dialog closes.

`tui_getkey` suits a program whose entire foreground may wait for input. `tui_key_pending` can expose transport errors while a blocking read can keep waiting. In a music player, poll and service playback between input passes. The mouse service reports motion separately from the keyboard. TUI’s cell conversion uses 6 × 8 pixels, a consideration when the console geometry differs. Call `tui_shutdown` on exit to attempt terminal and mouse restoration. Retain your own document so a subsequent surface can redraw it.

# 13 | Bitmap graphics, text and image transfer

The V9958 has its own memory and a command engine. A C pointer, a point on the visible display, and a pair of coordinates in the full bitmap name three different things. The graphics library lets you submit a rectangle without knowing its port sequence. You still have to know which page contains it and when the engine will have finished writing there.

### Acquire the display

Link `LIBS=gfx` and include `kos/gfx.h`. Finish text output and shut down an active TUI before calling `gfx_open`. The library acquires VIDEO exclusively and checks its direct-access backend. `gfx_get_info` reports mode and capabilities. A successful `gfx_set_mode` resets drawing state and leaves output disabled so that initial construction is invisible. Mode information cached in library state is insufficient evidence of a currently owned display. Pair every successful open with close. On return to text, initialize the surface anew and reconstruct its contents.

| Target picture | Encoding on one line | Good use of the format |
| --- | --- | --- |
| 512 × 212, 16 colours | 256 bytes, two palette indices per byte | Dense controls, crisp type, palette animation |
| 256 × 212, 256 colours | 256 bytes, one pixel per byte | Independent byte-sized pixels, direct bitmap drawing |
| 256 × 212, YJK | 256 bytes, four pixels share chroma | Host-encoded pictures with few target-side changes |
| 256 × 212, YJK+YAE | Shared chroma plus per-pixel palette selection | Labels or menus laid over photographic artwork |

### Budget the complete VRAM layout

For each mode a visible page occupies 212 × 256 = 54,272 bytes. The next display page begins at row 256. Screen-relative row 7 on page 1 is bitmap row 263. Commands using bitmap coordinates and a function selecting the visible page perform separate jobs. Painting at row 7 and flipping to page 1 cannot reveal that painting there.

@plate video

The bands outside the two pictures are convenient for frequently reused glyphs. Allocate them on paper first. The graphics pointer uses sprite tables, and an atlas can need both colour and mask material. A band is free only after those reservations and any application-owned images have been removed from it. A pointer update can be deferred while the CPU holds the VRAM address for an upload. Reissue the desired pointer position when the upload finishes.

### Draw, finish and present

`gfx_begin` batches commands. `gfx_end` submits at the end of a batch, and `gfx_flush` explicitly submits pending records. `gfx_wait` waits for submitted work to complete. A vertical blank provides a convenient page-switch boundary. It does not imply that the engine finished a long copy. For a coherent first frame, draw into the selected backing rows, submit, wait for completion, wait for blank where appropriate, select the completed page, then enable display. Check status at each step. A later animation can update the hidden page while the previous frame remains visible.

@plate chroma

Fills, copies, lines and ellipses have individual mode and alignment rules. A reversible cursor outline needs each covered pixel combined exactly once on each pass. Overlapping XOR spans at corners can undo each other within a single pass. In YJK four adjacent bytes contribute low bits to the chroma of their entire group. A palette overlay in YAE sets the attribute and the upper nibble for its pixel while preserving those low three bits. Otherwise the neighbour’s skin tone can change when you underline a word. Let the YAE-aware primitives handle partial groups. A whole group overwritten with palette pixels has different requirements.

Opaque text expands a glyph against a known background. Transparent text can reuse a VRAM atlas built with `gfx_text_atlas`. Select the glyph range, font, colours and off-screen rows to fit the surface. The 6 × 8 and 4 × 6 fonts trade legibility for density. Counted strings avoid reading beyond a fixed-width field. Transparent drawing can return a positive skipped-glyph count for characters outside the registered range. Font changes invalidate cached representations. Use the font API for replacements so the atlas can track them.

### Transport a picture a strip at a time

A KIMG file begins with a 16-byte header containing magic, version, mode, flags, palette count, dimensions and a little-endian 32-bit pixel length. RGB triples follow when a palette is present, then packed rows. Verify the metadata against the intended mode and dimensions before setting the destination. Host `tools/kimg.py convert` encodes artwork. The pack operation can wrap previously encoded pixels. Inspect the converted image at native resolution. Shared-chroma encoding makes a sharp coloured edge a different test from a smooth gradient.

`gfx_upload_begin` establishes a rectangle and one continuing CPU transfer. `gfx_upload_write` borrows its input for a call and returns a signed count. Keep chunks within 32,767 bytes and within the remaining extent. `gfx_upload_end` clears transfer state and diagnoses an incomplete rectangle. A short upload leaves its prefix in VRAM. Use a hidden page when partial content would be objectionable. For a complete picture, a 512-byte strip covers two full rows in every mode. This bounds the temporary buffer independently of the size of the display.

An XMEM upload source borrows an object and zone. Retain its reusable descriptor across successive chunks, then free the descriptor before the object. The KIMGLZ fast block decoder relies on a valid terminated block and sufficient caller storage. Perform format and bounds checks before admitting externally supplied data or use a prevalidated asset built with the application. Compression reduces file traffic and adds decoding work. Measure the complete strip transfer before choosing it.

### Inspect the transfer result

This helper writes two rows supplied by its caller. It assumes an acquired display in G6 and a 512-byte readable buffer. Each write takes place inside a single upload. End it on the failure path too, so the caller can start a fresh rectangle.

~~~c
#include "kos.h"
#include "kos/gfx.h"

static int put_two_rows(uint16_t y, const uint8_t *pixels)
{
    int sent, done;
    int rc = gfx_upload_begin(0, y, 512, 2);
    if (rc < 0) return rc;
    sent = gfx_upload_write(pixels, 512);
    done = gfx_upload_end();
    if (sent < 0) return sent;
    if (sent != 512) return -KOS_EIO;
    return done;
}
~~~

The width argument is in pixels. The write length is in bytes. Changing only the mode to the 256-column bitmap makes the width argument invalid, even though the byte count still represents exactly two full rows.

# 14 | Resource containers and asset lifetimes

A file handle is a scarce way to name one icon. KRES gives a program many named resources behind one backing file. The name identifies an entry, a resource cursor identifies the next byte within it, and the backing adapter performs the physical I/O. This arrangement suits both immutable releases and a working document whose contents change during an editing session.

### Names, records and capacity

Storage is counted in 512-byte records. Record zero holds the header. Catalog entries are 64 bytes, eight per record. Entry 11 begins 192 bytes into the second catalog record. Keys contain 1–48 non-NUL bytes and are sorted by unsigned bytes, a proper prefix preceding its extension. A slash is an ordinary byte in a key. Opening a resource named `font/small` does not open a filesystem directory.

An entry records a starting record, allocated capacity and used byte length. A 700-byte resource can occupy two records with 324 bytes to spare. A reader stops at 700. Increasing its length to 900 can reuse the extent. Increasing it to 1,400 requires space elsewhere if its capacity is still two records. KRES appends a larger extent and can leave abandoned records behind. Deletion likewise removes a name without shrinking the file. Compaction recovers that space in a separate operation.

### Choose a working format

A mutable container retains a working catalog and two areas for committing catalog generations. Budget a target-side catalog store large enough for the intended document. A sealed bundle has a fixed sorted catalog and needs no editable working copy. A lookup cache can save repeated I/O when the same keys recur. Account for that cache or provision XMEM when the target’s permanent bytes are dearer than the cost of a view change.

@plate kres-layout

Here the host tool imports `title.img` under the key `ui/title` and seals a release copy.

~~~sh
kres create EDIT.KPR
kres import EDIT.KPR title.img ui/title
kres verify EDIT.KPR
kres seal EDIT.KPR RELEASE.KPR
kres verify RELEASE.KPR
~~~

Install the appropriate KonaOS adapter before opening a container. A read-only application can use `kres_io_konaos_read`. Keep its context alive until all containers using it are closed. Obtain resource descriptors from a live container. Close staged operations and readers before closing their source. Copied descriptors can share the same physical file. Serialize seeks and reads through shared state even when logical cursors differ.

### What Save promises

The mutable flush first synchronizes changed payloads, writes and synchronizes the inactive catalog, writes and synchronizes the selecting header, then publishes clean local state. The old catalog remains named until the selector changes. Edits within an existing payload can already be visible through the old catalog. The header CRC covers bytes 00h–2Bh using polynomial 1021h and initial value FFFFh. It checks that header region. It supplies no rollback for a changed picture or score.

Opening checks header and catalog geometry. Full verification also inspects entry ordering, physical extent lengths and overlap. Validate the inner asset format separately. When compacting, allow room for a second file and check the promoted replacement before discarding a recovery copy. In this release iterator errors can be lost during compaction and a premature zero read can yield a deceptively successful sealed copy. For valuable material compare extracted lengths and contents with the source. The target adapter’s temporary and recovery names can collide after truncation.

### Resources larger than a window

A staged load has a stable destination object and a temporary pointer. Each step seeks the resource, opens a clipped destination view and reads until that span is filled. A failed step may have written part of its span while reporting no advance. Retry at the recorded offset. KEEP can retain the last closed prepared descriptor. Showing it gives access to the final span, which can start well into the object. An application wanting the first page must explicitly select the first page.

Close a shown view before stepping or cancelling. Release the staged operation before freeing its destination. A picture and a score can use independent cursors in one release file. Keep their container open until both readers finish.

### Probe an asset before decoding it

The caller lends this foreground routine an open container and four writable bytes. It reads the named asset’s signature and closes the descriptor. The decoder must still check dimensions, length and format-specific integrity fields.

~~~c
#include "kos.h"
#include "kos/kres.h"

static int asset_magic(kres_container *book, const char *name,
                       unsigned char out[4])
{
    kres_resource asset;
    unsigned int used = 0;
    int closed, rc = kres_get(book, name, &asset, KRES_OPEN_READ);
    if (rc < 0) return rc;
    while (used < 4) {
        rc = kres_read(&asset, out + used, 4 - used);
        if (rc <= 0) break;
        used += (unsigned int)rc;
    }
    closed = kres_rclose(&asset);
    if (rc < 0) return rc;
    if (used != 4) return -KOS_EIO;
    return closed;
}
~~~

The close result is observable on the successful path. If reading has already failed, preserving its error gives the caller the earliest explanation for the partial buffer.
