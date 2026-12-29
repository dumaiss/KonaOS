# KView with widgets

This is the next KView. It draws the widgets of programs and has no file browser. It replaces [the present one](../KView/README.md) once the browser exists as a program. Until then build an image with it like this, at the KonaOS root:

```sh
make -j8 KVIEW_DIR=UserSoftware/KDesk BUILD=build/kdesk/sys SYSTEM_DIR=build/kdesk build/kdesk/konaos.bin
```

- The cup menu starts ZShell, and under **Applications** up to 16 programs from `/fs/apps`. An APP of type `kview` runs beside the desktop, others get the whole screen.
- **F10** opens the menu, **F6** goes to the next window, **Ctrl+W** asks a window to close, **Ctrl+R** maximizes or restores it. The Window menu also minimizes, moves and sizes, and lists all windows. Tab, arrows, Enter and the space bar belong to the widgets, all other keys to the program in front.
- Escape leaves the desktop, but only when no window is open.

| File | |
|---|---|
| `main.c` | the loop, sessions on the screen, commands |
| `menu.c` | menu bar, menus, the panel |
| `windows.c` | order of the windows, moving and sizing |
| `clients.c`, `link.c` | commands and events of programs |
| `check.c` | checks everything a program sends |
| `place.c`, `widgets.c`, `lists.c`, `more.c` | places, looks, lists, and the other widgets |
| `input.c` | mouse and keys for widgets |
| `scene.c`, `draw.c`, `pages.c` | windows, clipped drawing, private pages |
| `launch.c` | starting programs |
