#!/usr/bin/env python3
"""Build an APP from a proven native executable, preview and KRES resources."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from exepack import ExeError, validate_image


TYPES = ("none", "kview", "tui", "cli", "null", "exclusive")


def field(text, width):
    """Encode a printable, zero-padded CP850 field, including full widths."""
    encoded = text.encode("cp850")
    if len(encoded) > width or any(byte < 32 or byte == 127 for byte in encoded):
        raise ValueError(f"metadata field must fit {width} printable CP850 bytes")
    return encoded.ljust(width, b"\0")


def icons(path):
    """Pack top-down four-grey icon rows, or return two missing planes."""
    if path is None:
        return bytes(286)
    rows = [row for row in path.read_text(encoding="ascii").splitlines() if row]
    if len(rows) != 22:
        raise ValueError("icons require six 10-pixel rows and sixteen 32-pixel rows")
    packed = bytearray()
    for i, row in enumerate(rows):
        if len(row) != (10 if i < 6 else 32) or set(row) - set("0123"):
            raise ValueError(f"invalid greyscale icon row {i + 1}")
        packed.extend(int(row[n]) * 16 + int(row[n + 1]) for n in range(0, len(row), 2))
    return packed


def make_app(args):
    """Publish a sibling staged build only after full input and output checks."""
    output = args.output.absolute()
    resources = args.resources.resolve() if args.resources else None
    if resources and output.resolve().is_relative_to(resources):
        raise ValueError("write the APP outside its resources directory")
    native = args.executable.read_bytes()
    validate_image(native)
    windows = args.kview.read_bytes() if args.kview else None
    if windows:
        validate_image(windows)
    preview = (b"KAPP\x01" + bytes([TYPES.index(args.type), 0, 0]) + field(args.name, 32) + field(args.version, 16) +
               field(args.author, 32) + field(args.description, 128) +
               bytes(10) + icons(args.icons))
    with tempfile.TemporaryDirectory(prefix=".apppack-", dir=output.parent) as staging:
        root = Path(staging)
        (root / "APPINFO").write_bytes(preview)
        (root / "EXEC.Z80").write_bytes(native)
        if windows:
            if resources:
                shutil.copytree(resources, root / "resources")
            else:
                (root / "resources").mkdir()
            resources = root / "resources"
            if (resources / "KVIEW.Z80").exists():
                raise ValueError("duplicate resource KVIEW.Z80")
            (resources / "KVIEW.Z80").write_bytes(windows)
        subprocess.run([str(args.kres.resolve()), "_app-build", "APPINFO",
                        "EXEC.Z80", str(resources) if resources else "", "bundle.app"],
                       cwd=root, check=True)
        (root / "bundle.app").replace(output)


def main():
    """Validate author inputs and report a concise packaging failure."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--name", required=True)
    parser.add_argument("--type", choices=TYPES, default="none",
                        help="how the program runs on the desktop")
    parser.add_argument("--kview", type=Path, metavar="EXE",
                        help="a second program with windows, which the desktop starts instead")
    parser.add_argument("--version", default="")
    parser.add_argument("--author", default="")
    parser.add_argument("--description", default="")
    parser.add_argument("--icons", type=Path, help="text file with 10x6 and 32x16 grey icon rows")
    parser.add_argument("--resources", type=Path)
    parser.add_argument("--kres", type=Path, default=Path(__file__).with_name("kres"))
    args = parser.parse_args()
    try:
        make_app(args)
    except (ExeError, ValueError, OSError, subprocess.CalledProcessError) as error:
        print(f"apppack: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
