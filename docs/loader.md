# The boot loader

The loader is a program of its own in flash page `00h`. It starts KonaOS, and it can load another KonaOS from a PC over the serial port. It needs no card, screen, keyboard or IOC. Normal updates never change it. [Source](../boot/loader.asm)

## Flash layout

| Pages | Size | |
|---|---:|---|
| `00h` | 8 KiB | loader |
| `01h–3Ch` | 480 KiB | KonaOS, at most 60 pages |
| `3Dh` | 8 KiB | free |
| `3Eh` | 8 KiB | [settings](settings.md) |
| `3Fh` | 8 KiB | always erased, for [closed zones](memory.md) |

`make flash-image` writes `build/konaos-flash.bin`: 512 KiB with loader and KonaOS, for a programmer. `make image` writes `build/konaos.img`, which the loader takes over the serial port, and `build/konaos.bin`, KonaOS alone from page `00h` on.

## At a reset

The loader shows its version and that of KonaOS on the serial port, 115,200 baud, 8N1. Then it waits 3 s and starts KonaOS. The wait is this long because on some boards a reset also resets the USB serial bridge, and the PC needs a moment to open the port again.

**To get to the monitor, hold Escape in the terminal program and press reset.** Without a valid KonaOS in flash the loader goes there by itself.

A normal start checks only the header of KonaOS with the first 256 bytes. The checksum of the whole image takes about 2.5 s, so it runs after flashing and with `V`.

## The monitor

| Key | |
|---|---|
| `I` | what is installed, and the flash chip (`BFB7` is the SST39SF040) |
| `L` | load an image from the PC into RAM |
| `V` | verify the checksums, in flash and in RAM |
| `F` | write the image from RAM to flash |
| `B` | start the installed KonaOS |
| `X` | start the image in RAM, the flash stays as it is |
| `R` | start again |

**To install a new KonaOS:**

1. Press `L`.
2. Send `konaos.img` with XMODEM. Use "1K" if the terminal program offers it. 45 pages take about 40 s.
3. Press `F`, then `Y`. This takes about 20 s if every block is new. `.` is a block that was right already, `#` a new one.
4. Press `B`.

**To try one without installing it,** press `X` instead of `F`. A reset brings the installed KonaOS back. The file store of the tried one stays in RAM, so programs have about 22 pages less.

`L` never writes to flash. `F` refuses to work without a complete image with the right checksums in RAM, or on another flash chip.

## From KonaOS

`kflash.exe` and `kboot.exe` run from the card. In `/fs/BIN` the shell finds them by name. Copy `konaos.img` to the card too. [Source](../user/update/update.c)

| | |
|---|---|
| `kflash /fs/konaos.img` | replaces the installed KonaOS and starts the new one |
| `kboot /fs/konaos.img` | starts a KonaOS from RAM. The flash stays as it is, and a reset returns to the installed one |

Both read the whole file first, about 10 s, and check it. Then they ask. **Every running program ends without a chance to save.** They refuse a damaged file, one that needs newer IOC firmware than the machine has, and `kflash` also a machine without the boot loader. Until the answer `Y` nothing has changed.

`kflash` needs about 20 s if every block is new. The screen stands still meanwhile, and the serial port shows the progress. If something goes wrong, the loader stays in its monitor on the serial port.

## If the power fails

The block with the header is erased first and written last, and in it the 256 bytes that the header covers come last of all. An unfinished KonaOS therefore has no valid header. The loader stays in its monitor, and `L` and `F` repair it. The loader's own page is never erased.

## For the next system

`kflash` enters the loader like a KonaOS image, by a jump to `0000h` in the system bank with interrupts off, flash page `00h` in entry 0 and SRAM page `FFh` in entry 7. Register I is `C3h`, and the complete image lies in SRAM from page `C3h` on. The loader checks the image, writes it without asking and starts again. A reset clears I, so nothing else gets there. `KLOAD` and the version 1 at `0070h` show that a loader knows this entry.

What the loader hands to KonaOS is described in [Where the image starts](boot.md#where-the-image-starts). It must stay the same for as long as the loader does. [Tests](../tests/test_loader.py) bring up an empty chip, damage the serial line and cut the power during `F`. [More tests](../tests/test_update.py) do the same with `kflash` and `kboot`.
