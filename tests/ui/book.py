"""Pictures for docs/kview-sdk.md, and a check that its examples are those of
book.c. Run from the root: PYTHONPATH=.:tests python3 tests/ui/book.py"""
import re
import subprocess
import sys

from PIL import Image

from replay import read_symbols
from tests.ui import clients, widgets
from tests.ui.clients import USER
from tests.ui.desktop import ROOT

OUT = ROOT / "docs/images/kview"
NAMES = ["panel", "label", "button", "tabs", "toggle", "input", "cycle", "scrollbar", "list",
         "grid", "matrix", "image", "menu", "alert", "prompt", "choice", "file", "progress"]
F10 = b"\x1b[21~"


def check():
    """Every piece of C in the chapter stands in book.c, or in sdk.md."""
    flat = lambda s: re.sub(r"\s+", " ", s)
    code = flat("".join((ROOT / n).read_text() for n in ("tests/ui/book.c", "docs/sdk.md")))
    wrong = 0
    for piece in re.findall(r"```c\n(.*?)```", (ROOT / "docs/kview-sdk.md").read_text(), re.S):
        for part in piece.split("\n\n"):
            if flat(part).strip() not in code:
                print("not in book.c:\n" + part)
                wrong += 1
    return wrong


class Book(clients.Clients):
    runTest = lambda self: None

    def __init__(self):
        super().__init__()
        self.d = widgets.NewDesktop()
        self.symbols = read_symbols(USER / "book/book.map")
        files = {"BOOK.EXE": (USER / "book.exe").read_bytes()}
        self.d.start(files)
        self.z, self.r, self.e = self.d.z, self.d.r, self.d.event
        for name in ("MAIN.MOD", "PRINT.MOD", "SCREEN.DEF", "SCREEN.MOD", "NOTES.TXT"):
            self.z.hid.fs2_add("SRC/" + name, b"x" * 300)

    gesture = widgets.Widgets.gesture

    def front(self):
        desk = self.kview("desk", 300)
        at = 18 * desk[14 * 18 + 15]
        return [int.from_bytes(desk[at + 2 * i:at + 2 * i + 2], "little") for i in range(4)]

    def save(self, name, box=None):
        left, top, right, bottom = box or self.front()
        vram = self.screen()
        image = Image.frombytes("P", (512, 212), bytes(v for b in vram for v in (b >> 4, b & 15)))
        colours = [round(c * 255 / 7) for r, g, b in self.colours() for c in (r, g, b)]
        image.putpalette(colours)
        image = image.crop((max(left - 6, 0), max(top - 3, 0), min(right + 6, 512), min(bottom + 3, 212)))
        # A pixel is twice as high as it is wide.
        image.resize((image.width, image.height * 2), Image.NEAREST).save(OUT / f"{name}.png", optimize=True)

    def colours(self):
        return [(a >> 4 & 7, b & 7, a & 7) for a, b in self.z.vdp.palette]

    def run_all(self):
        OUT.mkdir(parents=True, exist_ok=True)
        pid = widgets.Widgets.begin(self)
        for n, name in enumerate(NAMES):
            self.poke(pid, "page", bytes([n + 1]))
            self.run_ms(1500 if name != "progress" else 2600)
            if name == "cycle":
                self.save(name)
                self.z.hid.hid_queue.extend(b" ")
                self.run_ms(400)
                left, top, right, bottom = self.front()
                self.save("cycle-open", (left, top, right, bottom + 44))
                self.z.hid.hid_queue.extend(b"\x1b")
                self.run_ms(400)
            elif name == "menu":
                self.z.hid.hid_queue.extend(F10 + b"\x1b[C")
                self.run_ms(500)
                self.save(name, (0, 0, 330, 62))
                self.z.hid.hid_queue.extend(b"\x1b")
                self.run_ms(400)
            else:
                self.save(name)
            if n > 12:
                self.z.hid.hid_queue.extend(b"\x1b")
                self.run_ms(800)
            self.assertTrue(self.state(pid), name)


if __name__ == "__main__":
    if "check" not in sys.argv:
        subprocess.run(["make", "-C", str(USER.parents[1]), "build/user/book.exe"], check=True,
                       stdout=subprocess.DEVNULL)
        Book().run_all()
    sys.exit(check() > 0)
