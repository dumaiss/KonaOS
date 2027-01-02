# Using KonaOS

For everybody who works at a Zephyr-80 with KonaOS. To write programs, begin with the [tutorials](tutorials.md).

## Start the machine

Switch it on, or press reset. After a moment the desktop, **KView**, appears, with a card and a chip at the right. KonaOS is in the flash chip and starts without a card too. Your programs and files are on the card, which is the folder `/fs`.

| To | Do this |
|---|---|
| start with the shell instead of the desktop | hold **Escape** through reset, and let go at the prompt |
| always start with the shell | `kset root shell`, see [settings](settings.md) |
| go from the shell to the desktop | `desktop` |
| go from the desktop to the shell | **Return to Shell** in the cup menu. With programs open it asks first, because they end. Folders alone do not count |

Switch off only when no program is writing to the card. There is no command for it.

## The desktop

The bar at the top has the menu with the cup, the menus of the program in front, and the Window menu.

| Mouse | |
|---|---|
| left | chooses. Drag a title to move a window |
| double click | opens a line of a list |
| right | opens a menu for what is under the pointer |
| middle, the wheel pressed | goes to the next window |
| wheel | scrolls |

| Key | |
|---|---|
| **F10** | opens the menus. Arrows, Enter and Escape work in them |
| **F6** | next window |
| **Ctrl+W** | closes the window |
| **Ctrl+R** | makes it as large as the screen, or as before |
| **Tab** | next button, field or list |
| **Enter** | presses the button with the thick frame, opens a line |
| **Escape** | with no window open, leaves the desktop |

Everything can be done without a mouse. Each menu shows its keys: `^S` is Ctrl+S.

## Files and folders

A click on the card shows your files, one on the chip those of KonaOS in `/system`, which you cannot change. Enter or a double click opens a line:

- **A folder** opens in the same window, with **Ctrl+N** in a new one. Backspace goes up.
- **A program** starts. Its name ends in `EXE`, `APP` or `TTP`. **Ctrl+A** lets you type arguments for it first.
- **A document** opens in the program for its ending. The first time you are asked for that program. **Settings** in the cup menu changes the answer.

The File menu makes folders, renames, copies and deletes. Names have at most 8 characters, a dot and 3 more. The [file browser's page](../UserSoftware/KFiles/README.md) has all of its commands and limits.

## Programs

Copy a program to the card. If you put it into the folder `apps`, it is also in the cup menu under **Applications**.

- **Programs with windows** run beside each other.
- **Text programs** such as KonaEdit take the screen below the bar, and their menus are in it. The desktop returns when they end.
- **Games and other programs with graphics** take the whole screen.

While a program starts, the pointer is an hourglass. You can go on working meanwhile.

A program that no longer answers: choose **Stop a program** in the cup menu. What it has not saved is lost.

## Copy and paste

**Ctrl+C**, **Ctrl+X** and **Ctrl+V** work in text fields and in KonaEdit, and **Ctrl+A** selects all. There is one clipboard for all programs, for text of up to 8,176 characters. It is empty after the desktop has ended.

In the shell, and in text programs that do not use the mouse themselves, select with the left button: the text is copied when you let go. The right button types it at the prompt.

## The shell

**Shell** in the cup menu is a command line. `exit` returns to the desktop. Up and Down bring back the last five lines, **Ctrl+L** clears the screen.

Type the name of a program to start it, with its arguments after it. The shell looks in the current folder, in `/fs/BIN`, in `/system` and in `/fs/APPS`, and you can leave out `.exe` or `.app`. Put quotation marks around an argument with blanks.

| Command | |
|---|---|
| `help` | lists the commands |
| `ls [folder]` | lists a folder |
| `cd [folder]`, `pwd` | changes the current folder, shows it. `cd` alone goes to `/fs` |
| `cat file ...` | shows text |
| `cp from to`, `mv from to` | copies, moves or renames one file |
| `rm file ...` | deletes files, without asking |
| `mkdir folder ...`, `rmdir folder ...` | makes folders, removes empty ones |
| `stat path ...` | shows size and kind |
| `path [folder ...]` | shows or sets where the shell looks for programs |
| `echo text` | shows the text |
| `bg program` | starts it in the background, where it has no screen and no keyboard |
| `jobs`, `kill number` | lists what runs in the background, ends one |
| `exclusive program` | starts it while all others stand still |
| `reboot` | resets the machine |

`[exit 1]` after a program is the number it ended with. Nothing is shown for 0.

## A terminal instead of screen and keyboard

A PC on the serial port, 115,200 baud, 8N1, can take over the shell and text programs: press **Escape three times** in its terminal program. What they write then appears there as well. Keys that send many characters, such as F5 to F12, can get lost over serial. **Ctrl+O** opens the menus of text programs instead of F10.

## A new KonaOS

Copy `konaos.img` to the card, and `kflash.exe` and `kboot.exe` into its folder `BIN`. End your other programs first, and type in the shell:

| | |
|---|---|
| `kboot /fs/konaos.img` | tries it. A reset brings back the installed one |
| `kflash /fs/konaos.img` | installs it. Your settings stay |

Programs on the card may need new versions too. The shell says so: "incompatible EXE ABI". [The boot loader](loader.md) describes both commands, and installing from a PC.

## When something is wrong

| | |
|---|---|
| A program hangs | **Stop a program** in the cup menu, or `kill` in the shell |
| The whole machine hangs | reset. Files that were being written may be incomplete |
| The desktop does not start | hold Escape through reset, and look at the card from the shell |
| "Too many open files" | all programs together can have eight files open (four with IOC firmware up to level 77). Close one |
| Files are missing, but not those in `/system` | the card is not in, or cannot be read. Put it in and reset |
| Nothing appears at all | connect a PC to the serial port, hold Escape there and reset. [The boot loader](loader.md#the-monitor) can check the installed KonaOS and load another |
