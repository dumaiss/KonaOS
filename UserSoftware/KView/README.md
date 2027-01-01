# The earlier KView

**This desktop is no longer in the image.** [The present one](../KDesk/README.md) shows the widgets of programs, and [the file browser](../KFiles/README.md) is a program of its own. Build an image with this one at the KonaOS root:

```sh
make -j8 image KVIEW_DIR=UserSoftware/KView BUILD=build/old/sys SYSTEM_DIR=build/old build/old/konaos.bin
```

Its icon view and the pictures of APP files exist only here.

KView starts from ROM. Open **System**, select `shell.exe` and press Enter for a shell that returns to the desktop on `exit`. To leave the desktop for a fresh recovery shell, press Escape outside a menu or dialog. You can also hold Escape through reset and release it at the prompt. Type `desktop` in that root shell to start a fresh desktop. This command is unavailable to a child shell. See [startup and recovery](../../docs/boot.md#reset-to-launcher).

For a standalone card copy, build the kit with `make sdk` at the KonaOS root, then run `make -C UserSoftware/KView` to extract it and link the client. Copy `UserSoftware/KView/build/user/kview.exe` to `bin/KVIEW.EXE` on the card. Type `KVIEW` at the the shell prompt.

KView opens the available system and card roots. Each window keeps its own path, selection, layout and scroll position. The striped title identifies the front window. The title shows the current directory name. Choose **File → Show Path...** to read the complete path.

## Browse

- Click a mounted device on the right to open its root. KView takes a free slot when possible and otherwise reuses the front slot. Close both windows to return to the desktop.
- Click an item to select it. Double-click a folder, press Enter or choose **File → Open** to enter it. **Open Parent** or **P** moves up one directory and stops at the volume root.
- **Open in New Window** or **N** opens a selected folder in the free slot. With no selection it opens a second view of this directory. Close a window first if both slots are occupied.
- **View → List** or **L** reveals the complete name of the selected item. **Icons** or **I** shows folder tabs, documents and program badges. The two compact columns expand to eight with twelve pixels between neighboring labels. Each 48-pixel label fits a complete 8.3 name in the four-pixel font. Longer system names show nine characters and three dots. The list uses dark, light and white centres for ordinary files, folders and executable names respectively. APP icons arrive for visible items after the generic listing appears. Invalid or missing icons keep the generic badge. Refresh to see changes after replacing a package on the card.
- Click empty space or choose **View → Clear Selection** to deselect. Use arrow keys to move the selection. **Refresh** or **R** re-reads the directory, matching a selection by complete name and kind.
- Each window accepts **up to 64 entries**. A full window shows 48 icons or 20 list rows at once. Scroll to reach the rest. A larger directory, including a volume root, displays an overflow message with no selectable entries. An empty directory and a failed lookup have distinct messages. Retry with Refresh, go to the parent where available, or close the window. Paths include the volume name and allow 127 bytes before the terminator. A longer join leaves the original directory path available for Refresh. The card uses 8.3 names and permits up to 16 nested directories. The browser reports errors returned by the filesystem. If the provider ends enumeration without reporting an error, a partial listing can look complete.

## Work with files

- **Actions → New Folder...** or **G** creates a folder in the current Card window. **Rename...** or **E** changes the selected file or folder's name in its current parent. Edit the name, then press Enter or click **OK**. The card accepts one 8.3 name using its usual character rules.
- **Copy File...** or **C** shows the destination folder and a suggested filename. When the other window shows a Card directory, that directory is the destination. Otherwise a Card file can be copied in its own directory under a new name. To copy a System file, open the destination Card directory in the other window. Press Enter or click **Copy** to start. Existing destinations are protected.
- **Delete...** or **D** shows the complete item path. Press **Y** or click **Delete** to remove that file or empty folder. Escape or right-click cancels. A nonempty folder is refused. System is read-only.
- **Information** or **S** shows the selected item's path and type, and the file size in hexadecimal bytes. Use **Refresh** or **R** to reread the current directory. The views retain the provider's listing order and match surviving selections by complete name and kind.

Copy displays separate writing and readback progress. Escape, right-click or **Cancel** stops at a provider-call boundary. The source remains in place. An interrupted or unverified copy reports the full destination path when the destination may exist. That file can contain only a prefix or have an uncertain outcome. Check it before deciding whether to delete it. A verified copy was synced and read back byte for byte. The provider can hide a close error and readback does not establish power-loss durability.

Use Copy File and explicit Delete as separate commands when relocating a file. Move, recursive operations, multi-selection, alternative sorting and drag-to-copy are unavailable.

## Run a program

Double-click an EXE or APP, select it and press Enter, or choose **File → Open** to run it with an empty command line. Choose **File → Open with Arguments** or press **A** to enter up to 123 bytes. Type quotation marks and spaces as you would at the command line. Backspace corrects the draft, Enter launches and Escape cancels. Other documents stay closed. **Open in New Window** is a folder command.

KView releases mouse notifications when it gives up the display, so a child can use the mouse. Its next pointer wait reclaims the same channel after a return or a refused launch.

Each launch starts in the folder containing the file. Opening an [APP package](../../docs/app-sdk.md) verifies its current catalog and runs the included executable in place. KView restores its own working directory on return, refreshes both windows and retains selections that still match by name and kind. An hourglass appears before the program takes the display and input. Release the mouse buttons when the desktop returns before clicking again.

In **Open with Arguments**, press **F2** to request a console pause for this launch. The option starts off each time. A program built with the pause-aware console can keep its local output visible at close or exit. Press Space then a period to return. See the [SDK launch contract](../../docs/sdk.md#synchronous-launch-without-a-terminal-invitation) for which programs and routes can pause.

**Refused** names a program that could not start and gives the reason. **Exit** with four hexadecimal digits shows a completed program's nonzero return value. A working-directory restore failure appears separately. Enter or Escape dismisses the message. A normal zero return goes directly to the windows.

## Programs with windows

A program written for the desktop has windows beside KView's own. Several can run at once.

- Open it like any other program. The display changes briefly, then its windows appear. **Actions → Open on Desktop** or **B** starts it directly without that change. Use it only for programs that open windows. A console program started this way has no display.
- Drag, overlap and focus its windows like the folders. They have no scrollbar and cannot be expanded.
- The upper-left box or **W** asks the program to close the window. It may decline, for example because work is not saved. The other File and View commands apply to folders only.
- When a program ends, its windows disappear.
- Up to six programs can be connected, with four windows each and eight in all. The four folder windows are separate.
- While a menu, a panel or a drag is active, changes by programs wait. They also wait while another program has the display.
- **Return to Shell** closes the desktop. Connected programs then save and end, and the shell starts after the last one.

[Write such a program](../../docs/sdk.md#windows-on-the-desktop) with the calls in [desktop.h](../../user/sdk/include/kos/desktop.h). The connection is in [link.c](src/link.c), the windows in [clients.c](src/clients.c).

## Move and scroll

- The wheel scrolls the exposed pane under the pointer without changing keyboard focus. A click in a background window brings it forward. Only the front window shows scrollbar controls.
- The arrows step one row. Click the track or press Page Up or Page Down to move by a page. Drag the dark thumb to preview a position, then release to scroll once. Escape, the other button or losing the pointer cancels the drag. With all rows visible the thumb fills the track.
- Drag the front title and release to move. Escape cancels the outline. Right-click the active title or press Tab to send it behind the other window.
- Click the upper-right box, double-click the title or press **F** to expand and restore. A full window stays fixed until restored. There is no free resize. Click the upper-left box or press **W** to close.

## Menus and exit

Press and drag through a menu or click the title and then a command. Right-click a folder, file, directory background, mounted device or empty desktop for commands at that location. Press **M** to open the cup and use arrows and Enter to choose. Escape or an outside click cancels. Dismiss **About KView...** and **Show Path...** with Close, Enter or Escape.

Choose **Return to Shell** or press Escape outside capture to leave. A fresh launch starts at the roots. The arrow clips normally at the right and bottom edges. Its top-left pixel pair remains the hotspot. Blocking operations display an hourglass. Full-width list selection can finish a frame later than compact selection.
