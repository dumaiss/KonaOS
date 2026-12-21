# KView

Build the kit with `make sdk` at the KonaOS root, then run `make -C UserSoftware/KView` to extract it and link the client. Copy `UserSoftware/KView/build/user/kview.exe` to `bin/KVIEW.EXE` on the card. Type `KVIEW` at the ZShell prompt.

KView opens the available system and card roots. Each window keeps its own path, selection, layout and scroll position. The striped title identifies the front window. The title shows the current directory name. Choose **File → Show Path...** to read the complete path.

## Browse

- Click a mounted device on the right to open its root. KView takes a free slot when possible and otherwise reuses the front slot. Close both windows to return to the desktop.
- Click an item to select it. Double-click a folder, press Enter or choose **File → Open** to enter it. **Open Parent** or **P** moves up one directory and stops at the volume root.
- **Open in New Window** or **N** opens a selected folder in the free slot. With no selection it opens a second view of this directory. Close a window first if both slots are occupied.
- **View → List** or **L** reveals the complete name of the selected item. **Icons** or **I** shows folder tabs, documents and EXE badges. The two compact columns expand to eight with twelve pixels between neighboring labels. Each 48-pixel label fits a complete 8.3 name in the four-pixel font. Longer system names show nine characters and three dots. The list uses dark, light and white centres for ordinary files, folders and executable names respectively. An EXE suffix is a naming convention. The loader checks the actual file when you open it.
- Click empty space or choose **View → Clear Selection** to deselect. Use arrow keys to move the selection. **Refresh** or **R** re-reads the directory, matching a selection by complete name and kind.
- A window accepts **up to 32 entries**. A larger directory, including a volume root, displays an overflow message with no selectable entries. An empty directory and a failed lookup have distinct messages. Retry with Refresh, go to the parent where available, or close the window. Paths include the volume name and allow 127 bytes before the terminator. A longer join leaves the original directory path available for Refresh. The card uses 8.3 names and permits up to 16 nested directories. The browser can only report errors returned by the filesystem.

## Run a program

Double-click an EXE, select it and press Enter, or choose **Open** from File or the right-click menu. KView uses the complete path and passes an empty command line. Other documents stay closed. **Open in New Window** remains a folder command.

An hourglass appears before KView releases the display. While the program runs, it owns input. When it finishes, KView rebuilds both windows, refreshing each listing and retaining selections that still match. Let go of the mouse buttons before clicking again. Movement and clicks during the handoff may be lost.

**Launch refused** means the program did not start. **Exit** followed by four hexadecimal digits shows a program's nonzero return value. A zero return goes straight back to the windows. Enter or Escape dismisses the message. KView does not edit your files. A program you run may change them.

## Move and scroll

- The wheel scrolls the exposed pane under the pointer without changing keyboard focus. A click in a background window brings it forward. Only the front window shows scrollbar controls.
- The arrows step one row. Click the track or press Page Up or Page Down to move by a page. Drag the dark thumb to preview a position, then release to scroll once. Escape, the other button or losing the pointer cancels the drag. With all rows visible the thumb fills the track.
- Drag the front title and release to move. Escape cancels the outline. Right-click the active title or press Tab to send it behind the other window.
- Click the upper-right box, double-click the title or press **F** to expand and restore. A full window stays fixed until restored. There is no free resize. Click the upper-left box or press **W** to close.

## Menus and exit

Press and drag through a menu or click the title and then a command. Right-click a folder, file, directory background, mounted device or empty desktop for commands at that location. Press **M** to open the cup and use arrows and Enter to choose. Escape or an outside click cancels. Dismiss **About KView...** and **Show Path...** with Close, Enter or Escape.

Choose **Return to Shell** or press Escape outside capture to leave. A fresh launch starts at the roots. The arrow clips normally at the right and bottom edges. Its top-left pixel pair remains the hotspot. Blocking operations display an hourglass. Full-width list selection can finish a frame later than compact selection.
