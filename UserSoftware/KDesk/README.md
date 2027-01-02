# KView

The desktop of the local image, `/system/kview.exe`. It has the screen, keyboard and mouse, draws the windows and widgets of programs, and starts programs. It opens no folders itself: that is the work of [the file browser](../KFiles/README.md), which it starts in the background. Programs connect with [desktop.h](../../user/sdk/include/kos/desktop.h).

- A click on the card or the chip shows its folder in the file browser. If the browser has ended, KView starts it again.
- The cup menu opens the file browser, the shell and [Settings](../KSettings/README.md), and under **Applications** up to 16 programs from `/fs/apps`. An APP appears with the name from its APPINFO, every other program with its file name. An APP of type `kview` runs beside the desktop, others get the whole screen.
- **Shell** runs below the menu bar, also the text programs started from its prompt. The pointer and the menus work while they are busy. Keys go to the shell, or to a menu while one is open. Programs with graphics and programs built with an older SDK get the whole screen, and bar and text come back when they end. The Shell menu has **Paste** and **Quit**, which also stops a running command.
- **Copy and paste in the shell:** select text with the left button. It is copied when the button is released, without the blanks at the end of each line. Escape cancels. **Paste** in the menu or the right button types the text at the prompt, and each line end in it is an Enter. This works in every text program that does not use the mouse itself. KonaEdit does, and uses the same clipboard with Ctrl+C and Ctrl+V.
- **Text programs with menus,** such as KonaEdit, show them in the bar. **F10** opens them. They can also be started from a folder or from **Applications**, and the desktop returns after them.
- **Stop a program** in the cup menu lists every program that KView has started, also those without a window. Stop ends it without asking it, with all programs that it started itself. Unsaved work is lost, so KView asks first. Close (**Ctrl+W**) is the polite way. Programs started in the shell are not in the list, use `kill` there.
- **F10** opens the menu, **F6** goes to the next window, **Ctrl+W** asks a window to close, **Ctrl+R** maximizes or restores it. The Window menu also minimizes, moves and sizes, and lists all windows. Tab, arrows, Enter and the space bar belong to the widgets, all other keys to the program in front.
- **The right button** opens the menu of what is under the pointer: the first menu of the program for its window, in a list after selecting the row; Cut, Copy, Paste and Select All in a text field; the Window menu on a title; the cup menu on the background. Click an item, or keep the button down and release it there. A window behind comes forward first. In a grid the right button belongs to the program. **The middle button** goes to the next window, like F6.
- **Text fields:** select with the mouse, or everything with **Ctrl+A**. **Ctrl+C**, **Ctrl+X** and **Ctrl+V** copy, cut and paste. KView keeps the text for all programs in the page `KVCLIP`, see [clip.h](../../user/sdk/include/kos/clip.h).
- Escape leaves the desktop, but only when no window is open; **Return to Shell** in the cup menu always does. If programs still run that KView has started, it asks first. They have five seconds to end, then KonaOS stops them.

| File | |
|---|---|
| `main.c`, `act.c` | the loop, commands |
| `start.c` | start and end, the page of the clipboard, giving the screen away |
| `menu.c` | menu bar, menus, the panel |
| `windows.c` | order of the windows, moving and sizing |
| `clients.c`, `link.c` | commands and events of programs |
| `check.c`, `update.c` | check everything a program sends: whole blocks, then single changes and menus |
| `place.c`, `widgets.c`, `lists.c` | places, looks, and everything with rows: lists, grids, pictures |
| `more.c`, `looks.c`, `cells.c` | looks and keys of fields; tabs, toggles and cycles; bars, matrices, grids and pictures |
| `input.c`, `use.c` | mouse and keys for widgets |
| `terminal.c` | text programs below the menu bar |
| `copy.c`, `bits.asm` | their text: copying, pasting, keeping it while a program has the whole screen |
| `scene.c`, `draw.c`, `pages.c` | windows, clipped drawing, private pages |
| `launch.c` | starting and stopping programs |
