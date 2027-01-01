#!/usr/bin/env python3
"""Put the boot loader and a KonaOS image together for a whole flash chip.

flashimage.py <loader.bin> <konaos.img> <out.bin>

Page 00h gets the loader, the pages from 01h on the image; the settings page
3Eh and the parking page 3Fh stay erased (docs/loader.md).
"""

import sys
from pathlib import Path

if __package__:
    from tools import pack_image
else:
    import pack_image

PAGE = 0x2000
FLASH = 0x80000


def check_image(image):
    """Raise LayoutError unless `image` is a whole, undamaged KonaOS image."""
    header = image[pack_image.HEADER:pack_image.HEADER_END]
    if header[:7] != pack_image.HEADER_MAGIC + bytes((pack_image.HEADER_FORMAT,)) or \
            pack_image.crc16(image[:pack_image.HEADER_END]):
        raise pack_image.LayoutError("no valid KonaOS header")
    if len(image) != header[7] * PAGE or header[7] > pack_image.MAX_IMAGE_PAGES:
        raise pack_image.LayoutError("the image has not the size its header tells")
    if pack_image.crc16(image[pack_image.HEADER_END:]) != int.from_bytes(header[8:10], "little"):
        raise pack_image.LayoutError("the checksum of the image is wrong")


def build(loader, image):
    """The 512 KiB contents of the chip."""
    if not 0 < len(loader) <= PAGE:
        raise pack_image.LayoutError("the boot loader has %d bytes, more than one page" % len(loader))
    check_image(image)
    return (loader.ljust(PAGE, b"\xFF") + image).ljust(FLASH, b"\xFF")


def main(argv):
    if len(argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        data = build(Path(argv[1]).read_bytes(), Path(argv[2]).read_bytes())
    except pack_image.LayoutError as error:
        print("flashimage.py: %s" % error, file=sys.stderr)
        return 1
    Path(argv[3]).write_bytes(data)
    print("flashimage.py: %s, boot loader and KonaOS" % argv[3])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
