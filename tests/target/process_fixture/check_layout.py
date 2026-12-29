#!/usr/bin/env python3
"""Guard the standalone process fixture's linked reset and ISR layout."""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))

from ihx import LayoutError, parse_ihx
from mapcheck import parse_map


def checked_layout(map_path, hex_path):
    """Require nonoverlapping ranges and distinct reset copies to reserved SRAM."""
    areas, symbols = parse_map(map_path.read_text())
    extents = [(start, start + size, name)
               for name, (start, size) in areas.items() if start and size]
    extents.append((symbols["irq_isr_stack"], symbols["irq_isr_stack_top"], "ISR stack"))
    extents.sort()
    for left, right in zip(extents, extents[1:]):
        if left[1] > right[0]:
            raise LayoutError(f"{left[2]} [{left[0]:04x}, {left[1]:04x}) overlaps "
                              f"{right[2]} [{right[0]:04x}, {right[1]:04x})")

    mem = parse_ihx(hex_path.read_text(), top=0x80000)
    first, final = symbols["copy_table"], symbols["final_image"]
    if first >= final or (final - first) % 2 != 1 or mem[final - 1] != 0xFF:
        raise LayoutError("malformed fixture reset copy table")
    copies = {mem[at]: mem[at + 1] for at in range(first, final - 1, 2)}
    if len(copies) != (final - first - 1) // 2 or 0xFF in copies:
        raise LayoutError("duplicate source or early terminator in fixture reset copy table")
    destinations = set(copies.values())
    if len(destinations) != len(copies):
        raise LayoutError("duplicate SRAM destination in fixture reset copy table")
    if any(page < 0x80 for page in destinations):
        raise LayoutError("fixture reset copy destination is outside SRAM")
    # The linked reserve list ends immediately before the program descriptor.
    reserve = [mem[at] for at in range(symbols["_process_test_nucleus"],
                                       symbols["_process_test_program"])]
    if (not reserve or reserve[-1] != 0 or len(set(reserve[:-1])) != len(reserve) - 1
            or set(reserve[:-1]) != destinations):
        raise LayoutError("fixture reset copy destinations differ from the linked reserve list")
    windows = {"_PROC_TEST_XMEM": (0x16000, 0x1A000), "_PROC_TEST_META": (0xC000, 0xE000),
               "_BOOT": (0, 0x2000), "_PROG": (0, 0x2000),
               "_COMMON": (0xE000, 0xEF00), "_COMMON_DATA": (0xE000, 0xEF00),
               # Leave the RT jump and DAT mirrors below. The absolute
               # IM2 vector page has zero section origin in the link map.
               "_DATA": (0xEF30, symbols["irq_vector_page"]), "_INITIALIZED": (0xEF30, symbols["irq_vector_page"])}
    for start, stop, name in extents:
        # RST 30 lends caller page zero. Page copies borrow slots five
        # and six. Keep every active system range outside those windows.
        low, high = windows.get(name, (0x2000, 0xA000))
        if not low <= start < stop <= high:
            raise LayoutError(f"{name} is outside its fixture address window")
        for page in range(start // 0x2000, (stop - 1) // 0x2000 + 1):
            # The two upper ROM pages are reached only through fixture_manager.
            destination = (0x80 + page if name == "_PROC_TEST_XMEM" else mem[final + page])
            if page not in copies or destination != copies[page]:
                raise LayoutError(f"{name} ROM page {page:02x} lacks its fixture boot copy")
    return extents, copies


if __name__ == "__main__":
    linked = Path(sys.argv[1])
    try:
        regions, copies = checked_layout(linked.with_suffix(".map"), linked.with_suffix(".ihx"))
    except (KeyError, LayoutError) as exc:
        sys.exit(f"process fixture layout: {exc}")
    print("process fixture linked ranges:",
          ", ".join(f"{name} {start:04x}-{end - 1:04x}" for start, end, name in regions))
    print("process fixture reset copies:",
          ", ".join(f"{source:02x}->{target:02x}" for source, target in sorted(copies.items())))
