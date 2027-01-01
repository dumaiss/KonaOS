# Settings

A few small values survive a reset and an update of KonaOS. They lie in flash page `3Eh`, which no [image](boot.md#where-the-image-starts) and no [update](loader.md) touches. [Kernel source](../kernel/syscall/setting.c)

A setting has a name of 1 to 15 characters and a value of 1 to 64 bytes. There can be 64 of them, about 4 KB in all.

## Known settings

| Name | Value | Used by |
|---|---|---|
| `root` | `shell`: the machine starts with the shell. Anything else, or none: with the desktop | [the boot](boot.md). Escape at a reset still brings the shell |
| `open.TXT` | path of the program that opens documents with this ending, in capitals | [the file browser](../UserSoftware/KFiles/README.md). [Settings](../UserSoftware/KSettings/README.md) is the window for it |

Name yours after your program, such as `edit.tabs`.

## From the shell

`kset.exe` runs from the card. [Source](../user/kset/kset.c)

| | |
|---|---|
| `kset` | list all |
| `kset root` | show one |
| `kset root shell` | set one |
| `kset -d root` | remove one |

## From a program

`setting_get`, `setting_set`, `setting_delete` and `setting_name` in [setting.h](../user/sdk/include/kos/setting.h). They come with `kos.h`. `setting_opener` makes the name `open.TXT` from a file name.

**A write stops the whole system,** for some 20 ms, and when a block is full for up to about a second. Write when the user confirms, not while a slider moves. Setting the same value again costs nothing.

## In flash

The page has two blocks of 4 KiB, the unit that the chip erases. One is in use:

| Offset | |
|---:|---|
| 0 | `K`, `S` |
| 2 | number of the block, then its complement. The later number counts, modulo 256 |
| 4 | entries, one after the other, up to the first erased byte |

An entry is the size of the name, the size of the value, the name, the value and two check bytes. These are running sums, `a = 5Ah + all bytes` and `b = the sum of every a`. The last entry of a name counts, and one with an empty value removes it.

A new value is appended. When there is no room, the current values go to the other block. **The first byte of an entry and the header of a block are written last,** so after a power failure there is the old value or the new one. If something broken follows the last good entry, the next write moves to the other block.

[Tests](../tests/test_setting.py) read the page with a program of their own and cut the power at every step of a write.
