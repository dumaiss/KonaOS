# Drawing and interaction with libui

libui is for programs that have the whole screen and draw it themselves. For windows on the desktop, beside those of other programs, use [desktop.h](sdk.md#windows-on-the-desktop) instead.

Link an SDK application with `LIBS=ui:gfx` and include [kos/ui.h](../user/sdk/include/kos/ui.h). The application owns the event loop, storage, graphics lease and content. Acquire VIDEO with `gfx_open`, select `GFX_MODE_512x212_16` after each open and check both results. See [graphics sessions](gfx-sdk.md) for completion, streaming and release rules.

Call `ui_palette()` for four greys at 0–3 and a black sprite colour at 15. Supply any application colours at 4–14. The white menu bar occupies rows 0–10 including its black bottom rule. A vertical rule is two native pixels wide. Native horizontal pixels are about half as wide as they are tall.

A rectangle includes its left and top edges and excludes its right and bottom edges. Align horizontal edges to even coordinates. Keep a clip for each visible area. For example, these calls draw the part of a white pane below the bar.

```c
static const struct ui_rect work = {0, UI_BAR_HEIGHT, UI_WIDTH, UI_HEIGHT};
static const struct ui_rect pane = {20, 8, 318, 112};
int rc = ui_fill(&pane, &work, UI_WHITE);
```

Check the result before continuing. Use `ui_intersect` to calculate the same visible bounds for hit testing. Fills accept offscreen edges and clip before measuring width. Text and image calls made directly through libgfx still need their own checked bounds. Finish any batch, wait for submitted commands and enable the display when the initial scene is ready.

## Build the keyboard example

From the unpacked kit, run `make -C examples ui_menu`. Copy `examples/build/user/ui_menu.exe` to `bin/UIMENU.EXE` on the card. Run `UIMENU` in the shell. Press **M** and **Enter** to toggle the black box. Repeat to remove it. Choose **Quit** with **M**, **Down**, **Enter**. Escape cancels a menu or exits from the bare scene.

The example uses only the keyboard. It passes a zero-initialized event with one decoded key to the same menu tracker used by pointer clients. Keep the application in charge of commands. A nonzero command ID names one operation across all headings, context menus and shortcuts. A null row label draws a rule. Disable unavailable actions before opening the menu and keep the borrowed descriptions live and unchanged until closure.

## Dispatch a complete sample

Open the direct keyboard with `keyboard_open` and call `ui_keys_begin` with its handle. This graphical reader uses the SDK key vocabulary and parser on the translated keyboard queue. It is independent of inherited input, redirection and serial rescue. Run only one reader of that queue. Begin again after rebinding to discard partial parser state. Stop polling before closing the channel.

For keyboard-only input, call `ui_key_poll` first and handle any error. On zero, `ui_key_wait(0)` sleeps on the borrowed keyboard channel without consuming a byte. Check its result and poll again. A closed or replaced tag cannot arm the wait. See [ui_menu.c](../user/sdk/examples/ui_menu.c).

For a pointer client, open the mouse separately and call `mouse_init` with the 512×212 dimensions. Use `ui_poll` for scheduled work or `ui_wait` to suspend between samples. This uses `ui_key_wait(1)` after an empty poll and retries after three timer ticks or an earlier wake. The application reads the mouse after resuming. The mouse is sampled before the keyboard. A keyboard error can leave the tracker updated. End the session on either error without dispatching an event. Keyboard navigation still takes precedence when both inputs arrive in the same sample.

Keep native coordinates even when the display rounds X down to a pixel pair. Select the arrow once with `gfx_pointer_shape2`, then call `gfx_pointer_show` after motion. Its top-left pair is the hotspot. The device clips the rest at the right and lower edges. Replace the active pair through the same shape call when an application needs another cursor.

1. Draw the menu bar with `ui_bar` after setting up the scene. The first title is the cup. Each additional title has six pixels of horizontal padding at each edge.
2. On each sample, update the pointer, resolve the context target once and call `ui_menu_event` with the complete event. Keep the original target through command delivery. If a dialog already owns focus, call `ui_dialog_event` instead.
3. Handle errors first. Only `UI_PASS` leaves the sample available to the scene. On `UI_CONSUMED` start the next iteration. For a command, handle the ID exactly once. Never feed the opening sample to a new dialog or a dismissing click to newly exposed content.
4. End graphics work and release VIDEO before dropping the input channels. The caller owns the mouse handle and releases it with `unbind`.

Press a title and drag to an enabled command, or click a title and then click a command. Hovering switches open headings. A context menu opens on right press and swallows that release. **M** enters the bar. Use Left and Right for headings, Up and Down for enabled rows, Enter to invoke and Escape to cancel. A context menu has no headings, so Left and Right leave its selection unchanged. Release outside a dragged menu or click outside a latched menu to dismiss it. Losing mouse presence disarms an active press. Held input is ignored until a present report shows the buttons up. The keyboard remains usable independently. The mouse report has no live keyboard modifier state.

## Restore a covered rectangle

Use a single foreground tracker on page zero with zero display origin. Reserve space starting at line 256 for the tallest reachable popup. Its height is two border lines plus ten lines per command and five per separator, with at most 199 interior lines. Keep other assets outside that band. Keep the covered scene frozen and finish open uploads or batches before tracking. The menu copies only its fitted rectangle, restores it on close and handles the inverted heading separately. Graphics commands are ordered. Use `gfx_wait` when you need completed pixels.

A dialog may use the same area once the menu closes. Save the visible rectangle at the same X and a fixed destination Y of 256, reserving enough rows for the larger of the menu and dialog, with `gfx_copy_rect`, draw the dialog and give the tracker the inner face of its default button. It handles pressed feedback, Escape, Enter and release inside. After dismissal restore the rectangle before resuming the prior focus. Never stack these saves or reuse them after mode or lease changes. On a graphics error abandon the session and reconstruct the display from application state on a successful reopen.

Use `ui_confirm_event` when the outcome must distinguish acceptance from cancellation. Supply the affirmative key for that operation, or zero to accept only through the focused button. For a destructive action reached through a menu, a distinct affirmative key prevents a held menu key from approving the operation. Use `ui_edit_key` to edit a bounded draft while capturing input. For a slow operation, pass `ui_progress` a fully visible, nonempty half-open G6 rectangle with even horizontal edges and an even completion width from zero to full. Both spans are redrawn and the first graphics error is returned. The caller scales its work and owns polling, cancellation, the surrounding frame and any modal save. Call `gfx_wait` and allow a visible scan before starting synchronous work.

## Manage two windows

Keep a zero-initialized `struct ui_windows` in application storage. Use `ui_window_open` with a free slot and an even-edged frame below the bar. Each slot retains its normal bounds through `ui_window_full`. `ui_window_back` can lower or close the front slot. Associate view data and drawing routines with slot numbers in your application. A slot keeps its identity when it moves in depth.

Use `ui_target` to find the visible slot before `ui_part`. A wheel event belongs to the visible client under the pointer, even behind another window. Use the front slot for keyboard navigation. Leave the content origin and gutter fixed across activation. The title spans the top twelve lines including its lower rule. Inset the working area by two pixels on the left, eighteen on the right and one line at the bottom.

Send the first active title press and subsequent captured samples to `ui_title_event`. Use a live timer and pass `timer_now` counts on each press. During capture keep the surface unchanged so the next XOR erases the old outline exactly. On cancellation suppress held buttons through the next present all-up sample. A double-click requests full or restore. A move commits the new bounds. Preserve the old bounds before each call so you can repair exposed pixels after release.

For example, after an unobscured front move, use `gfx_copy_rect` to move its visible pixels, then subtract the new bounds from the old using `ui_exposed`. Redraw each returned rectangle from current application state. Clip the lower window to that rectangle and draw the desktop outside it. For a background scroll subtract the front frame from the lower client before drawing. Use `ui_tile` for partial bitmap and glyph edges. Direct text calls cannot clip partial glyphs. Keep reusable artwork disjoint from the menu save area and the top sixteen sprite lines. Rebuild it whenever its content or the graphics session changes.

The earlier [KView](../UserSoftware/KView/README.md) uses 72 lines for its largest menu and 77 for the shared modal save, so it borrows lines 256–332. The public menu allowance remains 199 lines. KView keeps the two sets of name strips at X 0–255 and 256–511, each on lines 336–479. Each slot has a 256 × 144 band of 64 × 9 pixel cells for icons or card list entries. Titles of program windows use two strips of 512 × 8 pixels on lines 480–495. KView lists up to 64 items per window. The first two blank pixels of a card row stay in the client, leaving room for a complete 8.3 name and its marker. System lists use rotating 128 × 9 strips for up to 20 visible names. KView renders newly needed rows before copying and splits each list copy at the 16-row column boundary. Menu dismissal leaves these pixels intact. A new listing, graphics session or view mode replaces the affected labels.

The SDK [placement rules](sdk.md#placement-and-callbacks) let KView share a CODE zone between scene drawing and glyph rendering. Keep live input, paths, selections and any data borrowed over a call in permanent storage. Window operations and the foreground launch loop remain resident. The glyph routines consume their built-in font tables while their CODE segment is mapped.

## Track a vertical scrollbar

Reserve eight lines for each arrow inside the active 14-pixel gutter. Use `ui_part` for `UI_UP`, `UI_DOWN` and `UI_TRACK`. Keep the gutter blank while inactive. The track between the arrows must have at least five lines for a draggable thumb. Use the same units for total rows, visible rows and offset, including a partial final row of icons in the total.

Initialize a caller-owned `struct ui_scroll` with `ui_scroll_set` after setting the offset and geometry. Read the track origin from `start`. Draw the thumb at its native `top` for `size` lines. The minimum is four lines. An empty or fully visible pane has a full-length, inert thumb. Clamp arrow, wheel and page motion to the available row range before updating the control.

Pass an active left press on the track to `ui_scroll_event`. A nonzero result requests a page in that direction. While `tracking` is set, route every complete sample directly to the same control, including final motion and release. Keep the layout, offset and content frozen and repaint just the preview thumb. When tracking ends, apply the returned state’s `offset` once, recompute geometry and repaint the content if it changed. Escape, a right button or lost presence cancels the preview. Consume the final event and set the menu tracker’s `suppress` if buttons remain down or the pointer is absent. Resume normal dispatch only after handing back capture.

## Edit a bounded text field

Give `ui_edit_key` a caller-owned draft with room for the field limit and its terminator. Send decoded keys from the dialog's keyboard capture. Printable bytes append, Backspace and Delete erase, Enter requests acceptance and Escape requests cancellation. Redraw on `UI_EDIT_CHANGED`. On `-KOS_ENOSPC` the draft retains its last valid contents. KView keeps the dialog open until the user erases a byte or cancels, so it never submits a truncated command line. The caller owns all drawing and decides when to copy the accepted draft to application state.

## Giving the display to a child

The earlier [KView](../UserSoftware/KView/src/main.c) ends menu and drag handling, posts the busy pointer, waits for outstanding commands, hides the pointer and closes graphics before [synchronous launch](sdk.md#synchronous-launch-without-a-terminal-invitation). Keep directory paths and window state in application memory. The next owner can replace every VRAM byte, including both menu saves and cached strips.

On refusal or return, reacquire graphics before drawing anything. Rebuild the mode, palette, artwork, menu state and both listings before accepting input. A fresh key decoder discards the parent's partial sequence. KView keeps its pointer position, discards one accumulated mouse report after display enable and ignores button actions until a connected report shows all buttons up. Keyboard commands remain available with the mouse absent. This transition policy belongs to the application.
