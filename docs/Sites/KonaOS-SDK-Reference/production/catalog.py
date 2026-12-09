"""Build the edition's API catalog from public declarations and editorial copy."""
from dataclasses import dataclass
from pathlib import Path
import re

P = Path(__file__).resolve().parent
BOOK = P.parent
ROOT = BOOK.parent
FONTS = ROOT / ".agents/skills/canvas-design/canvas-fonts"

# The ownership of a subsystem and its link settings are visible to the caller.
LIBRARIES = [
    ("base", "Base system SDK", "libkos · supplied by exe_program",
     "A program reaches the system through a path, a binding and a typed request. These interfaces cover process lifetime, files, devices, clocks and memory visibility. Keep track of who owns each handle and which calls borrow it. The same small integer can denote a file in one process and a completely different binding in another.",
     "kos.h kos/process.h kos/ipc.h kos/fs.h kos/console.h kos/key.h kos/mouse.h kos/joy.h kos/serial.h kos/xmem.h kos/seg.h kos/event.h kos/timer.h kos/rt.h kos/reader.h kos/stream.h kos/diag.h"),
    ("runtime", "Compact C runtime", "libkos · supplied by exe_program",
     "The target runtime supplies the C operations that a native utility uses most often. Its stream pool and integer widths are deliberately small. Pay attention to the unit a function returns. A short fread counts whole elements, ftell reports a logical byte position, and a successful buffered write can still be waiting for the card.",
     "klibc/stdio.h klibc/string.h klibc/fmt.h klibc/stdarg.h"),
    ("tui", "Text UI SDK", "libtui · LIBS=tui",
     "The text surface remembers each cell so a program can redraw a selection or restore the rectangle beneath a dialog. Window geometry, logical cursor position and physical terminal state have separate lifetimes. Draw related changes together and check the flush that makes them visible.",
     "tui.h"),
    ("widgets", "Text widget SDK", "libtui_widgets and libtui · LIBS=tui_widgets:tui",
     "Widgets work inside the current text window and borrow the application’s labels, lists and edit buffers. A render-only control fits an application that already owns its event loop. A modal helper runs the interaction itself. Decide before entry whether edits belong directly to the document or to a temporary copy.",
     "tui_widgets.h"),
    ("gfx", "Graphics SDK", "libgfx · LIBS=gfx",
     "An exclusive VIDEO session opens the way to the V9958 command engine and VRAM. A point belongs to a bitmap, a displayed page selects which rows can be seen, and an upload consumes packed bytes. Keep those units distinct when allocating atlas bands, positioning drawings and presenting frames.",
     "kos/gfx.h kos/kimg.h"),
    ("snd", "Sound SDK", "libsnd · LIBS=snd  /  low-level SOUND calls in libkos",
     "Start with the unit your clock consumes. Manual and tracker ticks advance musical state, a ZVG stream advances through timed register writes, and the PCM interrupt outputs one decoded sample. The foreground owns file reads and refills. Retain the reader, buffers and timer closure for as long as playback uses them.",
     "kos/sound.h kos/snd.h"),
    ("kres", "Resource container SDK", "libkres · LIBS=kres",
     "One KRES container can give a program separate logical cursors for artwork, music and document records while using one backing file. Open resources borrow their container and adapter. Keep the backing alive through the last read or staged load, and treat a mutable catalog flush as a checked part of saving.",
     "kos/kres.h kos/kres_konaos.h"),
]

MACROS = {
    "va_start": ("va_start(marker, last)", "Set the variadic cursor immediately after the last named stack argument. Use it inside the active variadic call with SDCC’s target calling convention."),
    "va_arg": ("va_arg(marker, type)", "Fetch the next argument and advance the cursor by the target size of its promoted type. The macro has no runtime type or end-of-list check."),
    "va_copy": ("va_copy(dest, src)", "Copy a variadic cursor so the two traversals can advance independently. Both cursors still depend on the original argument frame."),
    "va_end": ("va_end(marker)", "Invalidate the variadic cursor at the end of traversal. The argument frame remains owned by the active call."),
    "TUI_BUTTON": ("TUI_BUTTON(id)", "Convert a button ID into its bit in a 16-bit button mask. Combine masks for the choices offered by a message box."),
}

DECL = re.compile(r"^((?!(?:typedef|extern|return|_Static_assert|if)\b)[A-Za-z_]\w*(?:[ \t]+(?:[A-Za-z_]\w*[ \t]+)*|[ \t]*\*+[ \t]*)(?:\*+[ \t]*)?([A-Za-z_]\w*)\s*\([^;{}#]*?\)\s*;)", re.M)

@dataclass
class Entry:
    name: str
    signature: str
    description: str
    macro: bool = False

@dataclass
class Header:
    path: str
    title: str
    note: str
    source: str
    entries: list

@dataclass
class Library:
    key: str
    title: str
    link: str
    intro: str
    headers: list

def read_catalog(kit):
    include = kit / "include"
    notes = {}
    for row in (P / "functions.txt").read_text().splitlines():
        name, description = row.split(" | ", 1)
        if name in notes:
            raise ValueError(f"Duplicate description for {name}")
        notes[name] = description
    families = {}
    for line in (P / "families.tsv").read_text().splitlines():
        path, title, note = line.split("\t")
        families[path] = title, note
    public = {p.relative_to(include).as_posix() for p in include.rglob("*.h") if "abi" not in p.relative_to(include).parts}
    seen_paths, seen_names, seen_macros = set(), set(), set()
    libs = []
    for key, title, link, intro, paths in LIBRARIES:
        headers = []
        for path in paths.split():
            if path in seen_paths:
                raise ValueError(f"Duplicate header {path}")
            seen_paths.add(path)
            source = (include / path).read_text()
            code = re.sub(r"/\*[\s\S]*?\*/", lambda m: re.sub("[^\n]", " ", m[0]), source)
            entries = []
            for m in DECL.finditer(code):
                name = m[2]
                if name in seen_names:
                    raise ValueError(f"Duplicate declaration {name}")
                seen_names.add(name)
                entries.append(Entry(name, " ".join(m[1].split()), notes[name]))
            for name in re.findall(r"^#define\s+(\w+)\(", code, re.M):
                entries.append(Entry(name, *MACROS[name], macro=True))
                seen_macros.add(name)
            headers.append(Header(path, *families[path], source, entries))
        libs.append(Library(key, title, link, intro, headers))
    if seen_names != notes.keys() or seen_paths != public or seen_macros != MACROS.keys():
        raise ValueError("SDK surface and editorial inventory disagree")
    abi = [(p.relative_to(include).as_posix(), p.read_text()) for p in sorted((include/"abi").rglob("*.h"))]
    return libs, abi
