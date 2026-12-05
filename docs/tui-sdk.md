# Text UI architecture

## Using a text surface

libtui owns a logical text surface and output batching above the SDK console/key interfaces. libtui_widgets adds lightweight caller-owned widgets. [tui.h](../user/sdk/include/tui.h) and [tui_widgets.h](../user/sdk/include/tui_widgets.h) own exact API contracts; this is the single TUI architecture explanation.

## Console rendering

IOC/HID produces keyboard reports/VT100 input; console transports bytes or semantic RENDER requests. TUI maintains cells and UI state, selects RENDER or ANSI output and delegates key parsing to the SDK. Applications own UI policy and avoid mixing independent terminal/model writers.

## Core and widget layers

Lifecycle initializes console/model state. Screen/region/window/style code owns logical geometry and cells. Flush owns dirty/invert maps and physical tracking. Key/mouse members translate input; widgets draw controls and borrow labels/value buffers. The library uses static singleton storage without heap allocation.

## Drawing and input interfaces

Calls query actual geometry, install windows, write/interpret text, draw/fill/frame, save/restore cells, control cursor/style, transact/flush and poll/block for input. Return counts describe consumed/formatted input as declared, even if clipping prevents cell changes. [Console RENDER ABI](../abi/kos/console_render.h) owns the wire format; [key API](../user/sdk/include/kos/key.h) owns VT100 parsing.

Ordinary text interprets BS/TAB/LF/CR without implicit wrapping/scrolling. Literal-row assembly stores glyphs including controls and masks attributes to the low nibble; caller must supply supported binary 0/1 attributes. Windows use absolute screen rectangles; drawing/save rectangles are relative to the current window.

## Surface and window storage

The model has byte glyphs, two packed attribute nibbles per byte, dirty/invert bitmaps and row-pending hints. Even capacity stride indexes rows independently of the smaller actual grid. Init clamps console geometry to the linked archive capacity; SDK builds supply 85×26 or 128×35 grids.

There are four saved window rectangles and a transaction depth capped at eight. Push/pop saves rectangles only and homes the cursor; it does not snapshot style/cursor history. Saved-cell records contain glyph/attribute only, with no geometry. Caller retains nonaliasing storage and the matching clipped rectangle/window for restore.

Semantic styles resolve to normal/reverse attributes. Setting raw attr does not update semantic style. Physical cursor/attr/visibility tracking is separate from logical state and commits according to the selected transport.

## From initialization to shutdown

Init queries geometry, resets model before output and publishes initialized only after the final setup flush succeeds. Shutdown attempts mouse disable, pending output and terminal restoration, then clears initialized/depth regardless of transport errors.

Drawing marks pending cells; automatic flush occurs outside a transaction. Begin silently saturates at eight unmatched calls. End decrements before outer flush, so a failed flush does not restore depth. Explicit flush is allowed inside a transaction.

ANSI emits each dirty run with an explicit cursor sequence, conditional SGR and bytes, parks even a hidden cursor and syncs visibility. Only the final successful `console_flush` commits maps/global physical tracking; earlier physical effects persist on error. RENDER requires an exact acknowledged request length and commits that request's cells/tracking immediately; later requests can fail after earlier commits. ENOTSUP permanently selects ANSI, marking all cells for repaint if RENDER had worked.

Semantic one-row scroll flushes first, requires exact acknowledgment, then updates the clean model and blanks the exposed row. Keyboard polling prioritizes ready keys over mouse. Blocking getkey samples mouse initially and every third idle wake, not at a guaranteed frequency. Mouse uses fixed 6×8 conversion and cached console capability flags.

Widgets draw from borrowed arrays/NUL strings and mutate caller values only as their contracts specify. Input_run edits in place; ESC/error retains edits. Listbox renders/normalizes selection/top but does not contain an arrow/page navigation loop. Modal code uses one 60×16 static saved-cell buffer, refuses reentrancy and attempts restoration on every post-save exit.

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

## Ownership and clipping

Foreground singleton state and scratch are nonreentrant; event handlers must not mutate them. Literal-row assembly uses alternate BC/DE/HL, requiring interrupt entry to preserve those registers, and consumes four stacked argument bytes. Its private struct offsets match [tui_internal.h](../user/sdk/tui/src/tui_internal.h).

Keep unmatched begins within eight. Keep endpoints/request offsets/stride and cell capacity representable despite public byte coordinates. Save/restore buffers must not alias model/scratch; region clip output must not alias input because output is zeroed first. Caller-owned strings must terminate within representable scans.

## Partial rendering and cleanup

Init/flush failure can leave model/terminal bytes changed. RENDER failure preserves earlier acknowledged commits; ANSI retry retains pending maps but cannot retract emitted bytes, and underlying console buffering can discard unsent data/ignore short counts. A return value does not certify a screen rollback.

Byte endpoint arithmetic can wrap (including scroll top+height), literal nonbinary attrs can violate model assumptions, and widget NUL scans are unbounded with uint16 wrap unless callers prevent it. Mouse pointer move/hide/unbind statuses are ignored. Poll can update position without a new event while retaining prior event kind/payload; cached get does not consume it. Persistent swallowed input errors can keep a blocking wait alive.

Modal restore/final flush is best effort; the returned choice does not prove visible restoration, and no cursor/style snapshot is retained. These are actual implementation limits rather than stronger transactional semantics.

## Memory and output costs

Capacity arrays, per-row scratch and RENDER request byte offsets bound linked grids. Dirty spans and semantic requests reduce output relative to full repaint but no fixed latency, 52 Hz mouse service or lossless transport guarantee follows. Four-window/eight-transaction bounds are state capacities, not recursion guarantees.

## Implementation locator

[Lifecycle](../user/sdk/tui/src/tui_lifecycle.c) · [Private model](../user/sdk/tui/src/tui_internal.h) · [Screen](../user/sdk/tui/src/tui_screen.c) · [Regions](../user/sdk/tui/src/tui_region.c) · [Windows](../user/sdk/tui/src/tui_window.c) · [Flush](../user/sdk/tui/src/tui_flush.c) · [Literal text](../user/sdk/tui/src/tui_text.asm) · [Scroll](../user/sdk/tui/src/tui_scroll.asm) · [Keys](../user/sdk/tui/src/tui_key.c) · [Mouse](../user/sdk/tui/src/tui_mouse.c) · [Widgets](../user/sdk/widgets/src/widget_common.c) · [Modal](../user/sdk/widgets/src/widget_modal.c)

## Further reading

[SDK](sdk.md) · [Devices/console](devices.md) · [ABI](abi.md) · [Graphics](gfx-sdk.md)
