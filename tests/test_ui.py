"""Exercise independent libUI clients and the production desktop."""
import subprocess
import unittest
from pathlib import Path
from tests import test_gfx
from tests.ui import clip, files, hourglass, mouse76, programs, stopping, widgets


class TestUi(test_gfx.GfxReplay):
    def test_palette_and_visible_fill(self):
        here = Path(__file__).resolve().parent / "ui"
        subprocess.run(["make", "-B", "-j1", "uiprobe"], cwd=here, check=True)
        z = self.start({"UIPROBE.EXE": (here / "build/user/uiprobe.exe").read_bytes()})
        since, ops = len(z.glyphs), []
        z.hid.hid_queue.extend(b"/fs/uiprobe.exe\r")
        self.run_recording(z, ops, lambda z: test_gfx.OPS_DIRECT_INFO in ops)
        self.run_recording(z, ops, lambda z: z.vdp.regs[16] == 15 and
                           z.vdp.regs[1] & 0x40 and z.vdp.palette[15] == [0, 0])
        self.assertEqual(z.vdp.palette[:4], [[17*i, i] for i in (0, 2, 5, 7)])
        self.assertEqual(z.vdp.palette[4:15], [[16*i, 0] for i in range(1, 8)] +
                         [[0, i] for i in range(1, 5)])
        expected = bytearray([0x11]) * (256 * 212)
        for y in range(8, 16):
            expected[y*256:y*256+7] = bytes([0x33])*7
        self.assertEqual(z.vdp.vram[:len(expected)], expected)
        z.hid.hid_queue.extend(b"x")
        self.run_recording(z, ops, lambda z: "uiprobe 0" in "".join(z.glyphs[since:]))
        self.run_to(z, test_gfx.SHELL_PROMPT, since=since)
        self.assert_hold_sequence(ops)


class TestUiEvents(unittest.TestCase):
    def test_combined_capture_and_direct_decoder(self):
        import tempfile
        root = Path(__file__).resolve().parents[1]
        sdk = root / "user/sdk"
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            (work / "kos.h").write_text(
                '#include "kos/types.h"\n#include "kos/errno.h"\nint kos_input_wait(uint8_t, uint8_t);\n')
            cc = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                  "-I" + folder, "-I" + str(sdk / "kres/host"),
                  "-I" + str(root / "abi"), "-I" + str(sdk / "include")]
            subprocess.run(cc + ["-DKOS_UI_DIRECT", "-c", sdk / "src/key.c",
                                 "-o", work / "direct.o"], check=True)
            subprocess.run(cc + [root / "tests/ui/events.c", sdk / "ui/src/ui_menu.c",
                                 sdk / "ui/src/ui_input.c", sdk / "ui/src/ui_edit.c",
                                 sdk / "ui/src/ui_draw.c", sdk / "src/key.c",
                                 sdk / "src/key_state.c", work / "direct.o",
                                 "-o", work / "events"], check=True)
            subprocess.run([work / "events"], cwd=work, check=True)

    def test_window_geometry_and_title_capture(self):
        import tempfile
        root = Path(__file__).resolve().parents[1]
        sdk = root / "user/sdk"
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder) / "windows"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(sdk / "kres/host"), "-I" + str(root / "abi"),
                            "-I" + str(sdk / "include"), root / "tests/ui/windows.c",
                            sdk / "ui/src/ui_draw.c", sdk / "ui/src/ui_window.c", sdk / "ui/src/ui_scroll.c",
                            "-o", exe], check=True)
            subprocess.run([exe], check=True)


def load_tests(loader, tests, pattern):
    """Add the desktop and its file browser to the normal discovery."""
    for module in (widgets, files, stopping, clip, hourglass, mouse76, programs):
        tests.addTests(module.load_tests(loader, None, pattern))
    return tests
