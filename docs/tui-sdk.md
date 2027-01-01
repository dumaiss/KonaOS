# Text UI architecture

## Using a text surface

A text user interface is more than a stream of characters. A file manager needs to know which cells belong to its file list, which row is selected and what was beneath a temporary dialog. A program that only writes escape sequences to a terminal must reconstruct those details itself. libtui supplies the missing application-side model: a surface of logical character cells and their attributes, with a small set of operations that modify that surface.

The distinction between a logical text UI and the hardware display matters on the Zephyr-80. The local V9958 console is rendered into a bitmap, while another system configuration can provide an ANSI serial console. Both can present character cells, but they do not have the same efficient drawing operations. A TUI application can express changes to its logical surface without implementing a separate renderer for each console.

This is not a graphical desktop manager. It has rectangular text windows, cell coordinates and procedural controls rather than an arbitrary pixel canvas, overlapping window compositor or graphical application scheduler. A true graphical interface should instead build its presentation on [libgfx](gfx-sdk.md). The two libraries are complementary ways to use the hardware. A program using both coordinates VIDEO ownership and rebuilds its text display after graphics, as described in [Switching between a TUI and graphics](gfx-sdk.md#switching-between-a-tui-and-graphics).

## Console rendering

The foreground SDK decodes bytes from the selected HID or SERIAL input channel. TUI initialization synchronizes with the current session and preserves an incomplete key sequence. A serial output route uses ANSI bytes. Local semantic rendering runs in the application through libcon and libgfx while the application holds the VIDEO drawing object. Applications own UI policy and should avoid mixing independent writers to the same screen.

### Logical state and physical state

There are three layers involved in displaying a TUI screen:

```mermaid
flowchart TB
    App["Application: list contents, selection, dialog values and event loop"] --> Widgets["Widgets: drawing and bounded interaction helpers"]
    Widgets --> Core["libtui: cells, attributes, dirty spans, windows and cursor state"]
    Core --> Console["libcon in the foreground program"]
    Console --> Render["Semantic RENDER"]
    Render --> V9958["libgfx and V9958"]
    Console --> ANSI["ANSI byte stream"]
    ANSI --> Serial["Serial terminal"]
```

The application decides which object is selected or what an input field means. The widget library translates such values into changes to cells. The core remembers those cells, detects which parts need output and selects the appropriate console path. The foreground SDK chooses direct drawing or SERIAL output from the channel capabilities. None of these layers needs to store the application's directory entries or document content inside the nucleus.

For a V9958 console, the semantic RENDER interface can express an operation at the same level as the cell model. A change in selected row can become an inversion of existing cells rather than transmitting every glyph again. A full-width line scroll can use the SDK’s circular bitmap origin. ANSI output expresses the same desired surface through positioned runs of characters and supported terminal controls. The two routes are selected using reported capabilities, not by assuming a particular driver from the machine name.

The logical cell map is authoritative for the application's intended screen. A physical terminal can have already displayed some bytes of a request even if the request ultimately fails. Keeping separate dirty state and physical tracking allows the library to retain work that needs repainting without pretending that terminal output can be rolled back.

## Core and widget layers

Initialization sets up the console and cell model. Screen, region, window and style routines change the logical surface; flush routines track dirty cells, inversions and what has reached the display. Keyboard and mouse routines translate input, while widgets draw controls using application-owned labels and value buffers. The library keeps one shared set of state in static storage and does not allocate from a heap.

### Core and widget responsibilities

A window, a frame or a literal string are operations on a text surface. The core does not need to know whether the rectangle being drawn is a file selection dialog, a menu or a status display. The widgets library composes those operations into reusable controls. A render-only widget accepts application-owned values and draws the corresponding cells; a bounded interaction helper such as a menu or input loop additionally consumes keys and returns a result.

This is a deliberately small programming model. There is no need to allocate a permanent object tree for every button, label or field. A file manager can retain its own selection and list state, draw them through the widgets, process a key, update its state and redraw only the affected regions. Applications that do not need widgets can link and use the core independently.

## Drawing and input interfaces

Calls query actual geometry, install windows, write/interpret text, draw/fill/frame, save/restore cells, control cursor/style, transact/flush and poll/block for input. Return counts describe consumed/formatted input as declared, even if clipping prevents cell changes. The [render records](../abi/kos/console_render.h) are borrowed by an in-process call. The [key API](../user/sdk/include/kos/key.h) owns VT100 parsing.

Ordinary text interprets BS/TAB/LF/CR without implicit wrapping/scrolling. Literal-row assembly stores glyphs including controls and masks attributes to the low nibble; caller must supply supported binary 0/1 attributes. Windows use absolute screen rectangles; drawing/save rectangles are relative to the current window.

### Coordinates, clipping and cell representation

A drawing operation uses cell coordinates, not pixels. A window establishes an origin and a clipping rectangle in the logical screen. Positions passed to a widget are relative to that origin. Moving the window changes the placement of its children without requiring each widget to know the screen's absolute coordinates.

```mermaid
flowchart TB
    subgraph Screen["Screen: absolute origin (0,0)"]
        subgraph Window["Window: absolute origin (x,y), local origin (0,0)"]
            Label["Label at local coordinates"]
            OK["OK"] ~~~ Cancel["Cancel"]
            Label ~~~ OK
        end
    end
```

A cell contains a glyph byte and an attribute. CP850 includes box-drawing glyphs, so a frame can be represented in exactly the same cell map as ordinary text. The display backend determines how those glyphs are rendered. Semantic styles describe the role of a cell, such as normal text or selection; on the current console they resolve to the supported attributes rather than a general-purpose colour palette. Literal cell output is appropriate for glyphs whose byte values would otherwise be interpreted as controls.

Clipping prevents an operation relative to a window from modifying another part of the surface, within the documented representable coordinate range. It does not imply that the library's returned string count equals the number of cells actually changed. That count may describe the consumed text even when part of it was clipped. Keep the application's layout geometry within the linked surface capacity and actual console grid.

## Surface and window storage

The model has byte glyphs, two packed attribute nibbles per byte, dirty/invert bitmaps and row-pending hints. Even capacity stride indexes rows independently of the smaller actual grid. Init clamps console geometry to the linked archive capacity; SDK builds supply 85×26 or 128×35 grids. Below the menu bar of KView the console has 85×25.

There are four saved window rectangles and a transaction depth capped at eight. Push/pop saves rectangles only and homes the cursor; it does not snapshot style/cursor history. Saved-cell records contain glyph/attribute only, with no geometry. Caller retains nonaliasing storage and the matching clipped rectangle/window for restore.

Semantic styles resolve to normal/reverse attributes. Setting raw attr does not update semantic style. Physical cursor/attr/visibility tracking is separate from logical state and commits according to the selected transport.

### Memory cost is determined by the surface, not the number of widgets

The library keeps a complete logical model so it can repaint, invert or restore cells without asking a remote terminal what it previously displayed. Glyphs take one byte per cell; packed attribute nibbles take approximately half a byte each. Dirty and inversion tracking add bitmaps and row-level hints. The linked capacity determines the size of these arrays, even when the actual console reports a smaller screen.

For example, an 85×26 grid has 2,210 logical cells. The glyph array alone accounts for 2,210 bytes and the packed attribute array for 1,105 bytes, before stride padding, dirty tracking and other state. This arithmetic illustrates why an application should choose a suitable linked surface rather than assume a larger capacity has no cost. It is not a complete linked library budget.

A saved rectangle is a separate resource. It records the glyph and attribute of each covered cell, not the meaning of the widgets or the window's cursor/style history. The caller owns the matching geometry and save buffer. Push/pop changes the active clipping rectangle but does not automatically save the cells underneath a dialog. Those operations are separate so a simple subregion can be drawn without always allocating a saved screen image.

## From initialization to shutdown

Init queries geometry, resets model before output and publishes initialized only after the final setup flush succeeds. Shutdown attempts mouse disable, pending output and terminal restoration, then clears initialized/depth regardless of transport errors.

Drawing marks pending cells; automatic flush occurs outside a transaction. Begin silently saturates at eight unmatched calls. End decrements before outer flush, so a failed flush does not restore depth. Explicit flush is allowed inside a transaction.

ANSI emits each dirty run with an explicit cursor sequence, conditional SGR and bytes, parks even a hidden cursor and syncs visibility. Only the final successful `console_flush` commits maps/global physical tracking; earlier physical effects persist on error. RENDER requires an exact acknowledged request length and commits that request's cells/tracking immediately; later requests can fail after earlier commits. ENOTSUP permanently selects ANSI, marking all cells for repaint if RENDER had worked.

A semantic one-row scroll first flushes pending output. After an exact acknowledgment, it shifts the model and blanks the exposed row. Keyboard polling checks ready keys before the mouse. Blocking getkey samples the enabled mouse after an empty keyboard poll. It waits on the selected mouse channel and the keyboard. On level 77 the shared signal covers movement and button changes, including release without motion. A still mouse uses the keyboard recovery interval. Older controllers use a three-tick poll (nominally 19.2 ms), and a ten-tick poll after about half a second without motion or a held button. Actual dispatch and device service may take longer. A key, notification or subscribed event can wake it sooner. Mouse coordinates use a fixed 6×8 cell conversion and cached console capabilities.

Widgets use application-owned arrays and NUL-terminated strings. `tui_input_run` edits the supplied buffer in place, keeping those edits on Escape or error. The listbox draws and adjusts the selection and top row, but leaves arrow and page navigation to the application. Modal helpers share one 60×16 saved-cell buffer, reject nested use, and attempt to restore saved cells on every exit after saving.

### Rendering transactions and dirty cells

Changing one cell and immediately emitting its full positioning sequence would be an expensive way to update a screen. The core marks cells or runs as pending, groups related changes inside an explicit transaction and flushes them in a suitable order. A transaction is a batching boundary, not an atomic display transaction.

```mermaid
flowchart TB
    Begin["Begin transaction"] --> Title["Change title cells"]
    Title --> Rows["Draw file rows"]
    Rows --> Invert["Invert selected row"]
    Invert --> End["End outermost transaction"]
    End --> Gather["Gather pending changes"]
    Gather --> Send["Send semantic render requests or positioned ANSI runs"]
    Send --> Track["Update tracking according to acknowledgements"]
```

Nested transactions allow a widget to batch internal operations without forcing the entire application to repaint at each step, within the depth limit. An explicit flush can still submit work before an outer transaction ends. The ANSI path commits its global tracking after a successful final flush; the semantic path can commit acknowledged requests one at a time. A failure after one successful request cannot undo that earlier output. The application can deliberately retry pending cells or rebuild the desired surface if the terminal's physical state is uncertain.

A scroll also needs consistency between logical state and physical output. If the console successfully performs a semantic one-row scroll, the model must shift the same logical rows and mark the exposed row appropriately. Updating only the display would make subsequent dirty tracking and save/restore operate on stale cells.

### Input and the application event loop

Keyboard input arrives as text bytes or terminal-style sequences. The SDK's key decoder translates these into the application's key vocabulary. The TUI does not need to change IOC firmware to implement arrow keys. Escape is an example of why input decoding is a stateful operation: the same initial byte can be a standalone Escape or the beginning of a longer sequence.

Mouse input comes from a separate relative-report service. TUI tracks position in the coordinate system of its text cells and turns suitable changes into UI input. Mouse and keyboard events arrive independently, and the polling and blocking helpers sample them at different intervals.

The application retains the higher-level state. For example, the listbox knows how to draw a selection and normalize visible top/selection values, but the caller's event loop decides whether an arrow changes the selected file, whether Enter opens it or whether a mouse press triggers a different operation. A modal helper implements a particular bounded interaction; it is not a general message dispatch or window manager. This keeps the application responsive to other foreground work, such as servicing a music stream, when it chooses its own polling loop.

### Menus

`tui_bar_open` takes one constant description of all menus. Where the program runs decides who shows them:

| Place | Menus |
|---|---|
| below the menu bar of the desktop | KView shows them in its bar, after one with the name of the program and **Quit**. They open even while the program is busy |
| plain console, serial port | `tui_bar_key` draws them in row 0 |

The loop passes every key to `tui_bar_key`, which returns the ID of a chosen item or zero. F10 opens the menus everywhere, and without the desktop also Ctrl+O: over serial a key of more than three bytes, such as F5 to F12, can get lost. Row 0 belongs to the bar in all places, so the program always has the same size. `tui_bar_gray` and `tui_bar_update` make items gray, and `tui_bar_pause` keeps the menus closed while a dialog has a loop of its own. [tui_menu.c](../user/sdk/examples/tui_menu.c) is a complete example.

### Drawing and restoring a dialog

Query the screen once after successful `tui_init`. Push a window for the dialog so its child controls use local coordinates and clip at the same edge. Save the covered cells before drawing. Begin a transaction, draw the frame and widgets, then end it to flush the outermost transaction. On a failed outer flush the depth has already decreased. Inspect the error and deliberately flush/redraw the pending cells. Pop the window and restore the saved region before releasing its storage.

A selection change can use an INVERT record rather than retransmitting two labels. On the serial route, runs of dirty cells are positioned with ANSI sequences. Its emitted prefix may already be visible on error. Keep application selection and input state in caller-owned storage through retries.

### Calling the widget library

Include `tui_widgets.h` and link `LIBS=tui_widgets:tui`.  All widget
coordinates are relative to the active window.

```c
tui_statusbar("status");                 /* bottom row of the window */
tui_menubar(items, count, &selected);    /* top row; selected is an item ID */
tui_label(x, y, "label");
tui_button(x, y, "OK", TUI_ID_OK, focused);
tui_input(x, y, width, buffer, buffer_size);
tui_checkbox(x, y, "Enabled", &checked);
tui_listbox(&rect, &list);
tui_id_t id = tui_menu_run(items, count);
int committed = tui_input_run(x, y, width, buffer, buffer_size);
tui_id_t answer = tui_message_box(title, message, buttons);
tui_id_t answer = tui_confirm(title, message);
```

Render-only calls leave input policy to the application and redraw only the
cells they own.  `tui_menu_run()` starts on the first item and returns its ID,
or `TUI_ID_NONE` on ESC.  `tui_input_run()` accepts printable bytes, arrows,
HOME/END, BS/DELETE and returns 1 on ENTER, 0 on ESC, or a negative error.

### A modal overlay is saved surface state

A dialog typically occupies a rectangle over existing text. Before drawing it, the library or application saves the cells under that rectangle. Drawing occurs in a window whose local coordinates and clipping correspond to the dialog. When the interaction finishes, restoring the saved cells reconstructs the earlier logical surface; flushing makes the physical screen agree where output succeeds.

```mermaid
flowchart TB
    Main["Main surface"] --> Save["Save covered cells"]
    Save --> Draw["Draw dialog"]
    Draw --> Input["Input and result"]
    Input --> Restore["Restore saved cells"]
    Restore --> Main
```

The saved data does not contain the application's file list or the dialog's backing value. It is only a representation of what was visible. If a background application operation changes the meaning of that region while the dialog is active, the caller must reconcile its application state and redraw rather than assume that a saved image is a complete snapshot. Modal helpers also have a bounded shared save buffer and do not support arbitrary reentrancy.

## Ownership and clipping

Use the shared TUI state and scratch from one foreground operation at a time. Event handlers must not change them. Literal-row assembly uses alternate BC/DE/HL, requiring interrupt entry to preserve those registers, and consumes four stacked argument bytes. Its private struct offsets match [tui_internal.h](../user/sdk/tui/src/tui_internal.h).

Keep unmatched begins within eight. Keep rectangle endpoints, request offsets and row strides within their supported integer ranges, even though public coordinates are bytes. Save/restore buffers must not alias model/scratch; region clip output must not alias input because output is zeroed first. Caller-owned strings must terminate within representable scans.

## Partial rendering and cleanup

Initialization or flush can fail after changing the model or display. Earlier acknowledged RENDER requests stay applied. ANSI retries keep the pending-cell maps, but bytes already sent cannot be taken back; the console buffer can also discard unsent data or ignore short writes. An error leaves any output already displayed on screen.

Byte endpoint arithmetic can wrap (including scroll top+height), literal nonbinary attrs can violate model assumptions, and widget NUL scans are unbounded with uint16 wrap unless callers prevent it. Mouse pointer move/hide/unbind statuses are ignored. Poll can update position without a new event while retaining prior event kind/payload; cached get does not consume it.

With or without a mouse, `tui_getkey` checks the shared decoder before sleeping on standard input through the kernel. A subscribed event can run its callback while this blocking call is waiting. A refused arm returns `TUI_KEY_NONE`. Use a foreground caller with interrupts enabled. `tui_pollkey` remains nonblocking.

The SDK's `key_poll` converts negative console input errors to `KEY_NONE`, and TUI mouse polling only reports positive events. Consequently `tui_getkey` cannot distinguish a persistent underlying input failure from repeated polls with no input: it keeps waiting and has no timeout or error return for that failure. It does not repair the console or IOC transport. A program that needs to remain responsive to failure should use a foreground polling loop; `tui_key_pending` preserves negative keyboard/console errors for the caller to handle, while mouse errors require checking the relevant input API. Recovery belongs to the underlying service, not the blocking wait.

Modal helpers attempt to restore the saved cells and flush before returning the selected choice. Restoration can fail even when the choice is valid, and the saved cells do not include cursor or style state. Redraw from application state if the display needs rebuilding.

## Memory and output costs

The linked cell arrays, row scratch space and byte-sized RENDER offsets limit the screen grid. Dirty spans and semantic requests reduce the amount of output, but response time still depends on the console and the application’s polling loop. Mouse sampling follows idle wakes rather than a fixed 52 Hz clock, and transport errors can lose output. The four saved windows and eight transaction levels limit stored state; they do not make the library reentrant.

## Implementation locator

[Lifecycle](../user/sdk/tui/src/tui_lifecycle.c) · [Private model](../user/sdk/tui/src/tui_internal.h) · [Screen](../user/sdk/tui/src/tui_screen.c) · [Regions](../user/sdk/tui/src/tui_region.c) · [Windows](../user/sdk/tui/src/tui_window.c) · [Flush](../user/sdk/tui/src/tui_flush.c) · [Literal text](../user/sdk/tui/src/tui_text.asm) · [Scroll](../user/sdk/tui/src/tui_scroll.asm) · [Keys](../user/sdk/tui/src/tui_key.c) · [Mouse](../user/sdk/tui/src/tui_mouse.c) · [Widgets](../user/sdk/widgets/src/widget_common.c) · [Modal](../user/sdk/widgets/src/widget_modal.c)

## Further reading

[SDK](sdk.md) · [Devices/console](devices.md) · [ABI](abi.md) · [Graphics](gfx-sdk.md)
