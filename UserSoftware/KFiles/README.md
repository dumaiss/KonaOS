# Files, the file browser of KView

An ordinary program with windows, `/system/files.exe`. [KView](../KDesk/README.md) starts it with the desktop and tells it which folder to show. It sleeps while it has no window.

- **Folders:** up to four windows. Enter or a double click opens a folder in the same window, **Ctrl+N** in a new one. Backspace, Ctrl+U or the line `..` goes up. If a folder is already open, its window comes to the front.
- **Programs:** Enter starts an EXE or APP, **Ctrl+A** asks for arguments first. A TTP, shown as "Command", always asks. Text programs run below the menu bar of the desktop. A document opens in the program that [Settings](../KSettings/README.md) has for its ending. If there is none, Files asks for it and keeps the answer.
- **Order:** by name, size or kind, in the View menu. Folders come first. **F5** reads the folder again. Sizes appear a moment after the names, because the card has to look up each file.
- **Files:** New Folder, Rename, Copy File (**Ctrl+C**), Delete (**Ctrl+D** or Delete) and Information (**Ctrl+I**). Copy proposes the folder of another window on the card. It never replaces a file, compares the copy with the original, and deletes it again if anything went wrong or you cancel. Only empty folders can be deleted.
- **Limits:** the first 255 entries of a folder. Names on the card have at most 8 and 3 characters. `/system` is read-only.

| File | |
|---|---|
| `main.c` | connection, events, sizes in idle moments |
| `window.c` | windows, menus, going from folder to folder |
| `folder.c` | reading, sorting, the rows of the list |
| `work.c` | the commands and their dialogs |
| `copy.c` | copying and comparing one file |

The names of a folder lie in one 8 KB page of extended memory for each window. It uses the same addresses as the desktop's shared page, so it is open only between two calls of the library.
