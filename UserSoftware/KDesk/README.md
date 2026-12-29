# KView

The desktop of the local image, `/system/kview.exe`. It has the screen, keyboard and mouse, draws the windows and widgets of programs, and starts programs. It opens no folders itself: that is the work of [the file browser](../KFiles/README.md), which it starts in the background. Programs connect with [desktop.h](../../user/sdk/include/kos/desktop.h).

- A click on the card or the chip shows its folder in the file browser. If the browser has ended, KView starts it again.
- The cup menu opens the file browser and ZShell, and under **Applications** up to 16 programs from `/fs/apps`. An APP of type `kview` runs beside the desktop, others get the whole screen.
- **F10** opens the menu, **F6** goes to the next window, **Ctrl+W** asks a window to close, **Ctrl+R** maximizes or restores it. The Window menu also minimizes, moves and sizes, and lists all windows. Tab, arrows, Enter and the space bar belong to the widgets, all other keys to the program in front.
- Escape leaves the desktop, but only when no window is open.

| File | |
|---|---|
| `main.c`, `act.c` | the loop, sessions on the screen, commands |
| `menu.c` | menu bar, menus, the panel |
| `windows.c` | order of the windows, moving and sizing |
| `clients.c`, `link.c` | commands and events of programs |
| `check.c`, `update.c` | check everything a program sends: whole blocks, then single changes and menus |
| `place.c`, `widgets.c`, `lists.c` | places, looks, and everything with rows: lists, grids, pictures |
| `more.c`, `looks.c`, `cells.c` | looks of fields; tabs, toggles and cycles; bars, matrices, grids and pictures |
| `input.c`, `use.c` | mouse and keys for widgets |
| `scene.c`, `draw.c`, `pages.c` | windows, clipped drawing, private pages |
| `launch.c` | starting programs |
