# The boot loader

The loader is a program of its own in flash page `00h`. It starts KonaOS, and it can load another KonaOS from a PC over the serial port. It needs no card, screen, keyboard or IOC. Normal updates never change it. [Source](../boot/loader.asm)

## Flash layout

| Pages | Size | |
|---|---:|---|
| `00h` | 8 KiB | loader |
| `01h–3Ch` | 480 KiB | KonaOS, at most 60 pages |
| `3Dh` | 8 KiB | free |
| `3Eh` | 8 KiB | kept for settings |
| `3Fh` | 8 KiB | always erased, for [closed zones](memory.md) |

`make flash-image` writes `build/konaos-flash.bin`: 512 KiB with loader and KonaOS, for a programmer. `make image` writes `build/konaos.img`, which the loader takes over the serial port, and `build/konaos.bin`, KonaOS alone from page `00h` on.

## At a reset

The loader shows its version and that of KonaOS on the serial port, 115,200 baud, 8N1. Then it waits 0.3 s and starts KonaOS.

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

## If the power fails

The block with the header is erased first and written last, and in it the 256 bytes that the header covers come last of all. An unfinished KonaOS therefore has no valid header. The loader stays in its monitor, and `L` and `F` repair it. The loader's own page is never erased.

## For the next system

What the loader hands to KonaOS is described in [Where the image starts](boot.md#where-the-image-starts). It must stay the same for as long as the loader does. [Tests](../tests/test_loader.py) bring up an empty chip, damage the serial line and cut the power during `F`.
