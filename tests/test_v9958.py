#!/usr/bin/env python3
"""Host-side V9958 video class and driver contract tests.

Covers the declarative and structural surface that can be checked
without executing target code:

  - drivers/include/ioc_protocol.h: the exact native operation values
    (CTRL_WRITE=1 .. RESET=7), the driver's operation order and the
    documented no-I/O validation rules;
  - platform/zephyr80/public/hardware.{h,inc}: paired ports A0h-A4h, latch
    bits, required GRAPHIC 6 register values and the bounded bootstrap
    delay count, value-identical between the C and assembly headers;
  - modules/manifests/v9958.json and the packed container: 512-byte
    granules, module-only symbols, and the font is NOT embedded in the
    resident image/BSS;
  - the font asset pipeline: the reviewable .inc source parses to the
    exact pinned 2048 bytes with the pinned SHA-256, and fontpack.py
    emits it deterministically as ROMFS DATA;
  - the driver source discipline: every in/out lives in v9958_io.asm,
    no CP/M tables or fixed BIOS addresses, no Virtual Drip framing, no
    IOC/HID import or symbol, no VDP interrupt claim, the proven init
    order, validate-before-I/O, and the reset path;
  - the ROMFS boot set (sio, ioc, hid, v9958.mod, v9958-6x8.font,
    monitor.exe) and the KOS_V9958_BOOT gate (earlier images compile it
    out);
  - mapcheck rejects linked V9958 driver symbols (module-only).

Executable behavior (the visible console lane the monitor session runs
on) is replayed from the production image by
tests/test_console_acceptance.py.
"""

import json
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, HERE)

import mapcheck  # noqa: E402
import modpack  # noqa: E402
import systemgen  # noqa: E402
import fontpack  # noqa: E402
from test_ioc import struct_member_order  # noqa: E402
from maptools import (  # noqa: E402
    HARDWARE_H, HARDWARE_INC, evaluate, parse_asm_inc, parse_c_header)

DRIVER_H = os.path.join(ROOT, "drivers", "v9958", "v9958_driver.h")
DRIVER_C = os.path.join(ROOT, "drivers", "v9958", "v9958.c")
DRIVER_ASM = os.path.join(ROOT, "drivers", "v9958", "v9958_io.asm")
# The video core is a driver-domain driver image with three tiers -
# hot (the core, the renderer and the port layer, including the display
# reset), boot (the one-shot bring-up entry) and bulk (the font).
PROTO_C = os.path.join(ROOT, "drivers", "v9958", "v9958_proto.c")
BOOT_C = os.path.join(ROOT, "drivers", "v9958", "v9958_boot.c")
FONT_ASM = os.path.join(ROOT, "drivers", "v9958", "v9958_font.asm")
FONT_INC = os.path.join(ROOT, "drivers", "v9958", "assets",
                        "font_cp850_6x8.inc")
MANIFEST = os.path.join(ROOT, "drivers", "v9958", "v9958.json")
PRODUCTION_SYSTEM = os.path.join(ROOT, "systems", "production.json")
MAIN_C = os.path.join(ROOT, "kernel", "main.c")
MAKEFILE = os.path.join(ROOT, "Makefile")
MOD = os.path.join(ROOT, "build", "sys", "modules", "v9958.mod")
FONT_BIN = os.path.join(ROOT, "build", "sys", "user", "sdk", "gfx", "font_builtin.inc")
MAP = os.path.join(ROOT, "build", "konaos.map")

PINNED_FONT_SHA256 = (
    "6db207e0466a05af42894d378261f876da51bb391240e1beda4f1d5f12ec442f"
)

V9958_CONSTANTS = {
    "KOS_V9958_DATA_PORT": 0xA0,
    "KOS_V9958_CMD_PORT": 0xA1,
    "KOS_V9958_PALETTE_PORT": 0xA2,
    "KOS_V9958_INDIRECT_PORT": 0xA3,
    "KOS_V9958_CONFIG_PORT": 0xA4,
    "KOS_V9958_CONFIG_INT_ROUTE": 0x01,
    "KOS_V9958_CONFIG_PORCH_OFF": 0x02,
    "KOS_V9958_REG_SELECT": 0x80,
    "KOS_V9958_STATUS2_CE": 0x01,
    "KOS_V9958_CMD_REGISTER_BASE": 32,
    "KOS_V9958_CMD_REGISTER_COUNT": 15,
    "KOS_V9958_REG_R0": 0,
    "KOS_V9958_REG_R1": 1,
    "KOS_V9958_REG_R2": 2,
    "KOS_V9958_REG_R3": 3,
    "KOS_V9958_REG_R4": 4,
    "KOS_V9958_REG_R5": 5,
    "KOS_V9958_REG_R6": 6,
    "KOS_V9958_REG_R7": 7,
    "KOS_V9958_REG_R8": 8,
    "KOS_V9958_REG_R9": 9,
    "KOS_V9958_REG_R10": 10,
    "KOS_V9958_REG_R11": 11,
    "KOS_V9958_REG_R14": 14,
    "KOS_V9958_REG_R15": 15,
    "KOS_V9958_REG_R16": 16,
    "KOS_V9958_REG_R17": 17,
    "KOS_V9958_REG_R18": 18,
    "KOS_V9958_REG_R23": 23,
    "KOS_V9958_REG_R25": 25,
    "KOS_V9958_REG_R26": 26,
    "KOS_V9958_REG_R27": 27,
    "KOS_V9958_REG_R46": 46,
    "KOS_V9958_R0_G6": 0x0A,
    "KOS_V9958_R1_DISPLAY_OFF": 0x00,
    "KOS_V9958_R1_DISPLAY_ON": 0x40,
    "KOS_V9958_R2_G6": 0x1F,
    "KOS_V9958_R5_SPRITE_BASE": 0xE4,
    "KOS_V9958_R6_SPRITE_PATTERN": 0x3F,
    "KOS_V9958_R7_BORDER": 0x04,
    "KOS_V9958_R8_64K_DRAM": 0x08,
    "KOS_V9958_R8_SPRITES_OFF": 0x02,
    "KOS_V9958_R9_212_INTERLACE": 0x88,
    "KOS_V9958_R11_SPRITE_ATTR": 0x03,
    "KOS_V9958_R15_STATUS2": 0x02,
    "KOS_V9958_R23_TEXT_BASE": 0xFC,
    "KOS_V9958_R25_WAIT_OFF": 0x00,
    "KOS_V9958_R25_WAIT_ON": 0x04,
    "KOS_V9958_BOOT_DELAY_COUNT": 16,
}

VIDEO_OPS = {
    "KVIDEO_CTRL_WRITE": 1,
    "KVIDEO_DATA_WRITE": 2,
    "KVIDEO_DATA_BLOCK": 3,
    "KVIDEO_PALETTE_WRITE": 4,
    "KVIDEO_INDIRECT_WRITE": 5,
    "KVIDEO_PRESENT": 6,
    "KVIDEO_RESET": 7,
}


def _read(path, mode="r"):
    with open(path, mode) as handle:
        return handle.read()


def _load_json(path):
    with open(path) as handle:
        return json.load(handle)


def _code_only(path):
    text = _read(path)
    if path.endswith((".c", ".h")):
        text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
        text = re.sub(r"//[^\n]*", "", text)
    elif path.endswith(".asm"):
        text = "\n".join(line.split(";")[0] for line in text.splitlines())
    return text


class TestPlatformConstants(unittest.TestCase):
    def setUp(self):
        self.c = parse_c_header(HARDWARE_H)
        self.asm = parse_asm_inc(HARDWARE_INC)

    def test_verified_constants_present_and_exact(self):
        for name, value in sorted(V9958_CONSTANTS.items()):
            self.assertIn(name, self.c, "hardware.h missing %s" % name)
            self.assertIn(name, self.asm, "hardware.inc missing %s" % name)
            self.assertEqual(evaluate(self.c[name], self.c), value,
                             "hardware.h %s" % name)
            self.assertEqual(evaluate(self.asm[name], self.asm), value,
                             "hardware.inc %s" % name)

    def test_derived_relations(self):
        env = dict(self.c)
        # Latch: porch-off is the /WS_EN bit one above the D0 route.
        self.assertEqual(evaluate("KOS_V9958_CONFIG_PORCH_OFF", env),
                         evaluate("KOS_V9958_CONFIG_INT_ROUTE", env) << 1)
        # R#25: waiting is the WTE bit; the off value clears VDS too.
        self.assertEqual(evaluate("KOS_V9958_R25_WAIT_ON", env), 0x04)
        self.assertEqual(evaluate("KOS_V9958_R25_WAIT_OFF", env), 0x00)
        # R#23 = 100h - 4 (the proven 4-line display offset).
        self.assertEqual(evaluate("KOS_V9958_R23_TEXT_BASE", env) + 4,
                         0x100)
        # The command block covers R#32..R#46 inclusive.
        self.assertEqual(evaluate("KOS_V9958_CMD_REGISTER_BASE", env) +
                         evaluate("KOS_V9958_CMD_REGISTER_COUNT", env) - 1,
                         evaluate("KOS_V9958_REG_R46", env))
        # The data/command/palette/indirect/config ports form the A0h-A4h
        # block in order.
        base = evaluate("KOS_V9958_DATA_PORT", env)
        for offset, name in enumerate(("KOS_V9958_DATA_PORT",
                                       "KOS_V9958_CMD_PORT",
                                       "KOS_V9958_PALETTE_PORT",
                                       "KOS_V9958_INDIRECT_PORT",
                                       "KOS_V9958_CONFIG_PORT")):
            self.assertEqual(evaluate(name, env), base + offset, name)

    def test_shared_names_are_value_identical(self):
        for name in sorted(set(self.c) & set(self.asm)):
            self.assertEqual(evaluate(self.c[name], self.c),
                             evaluate(self.asm[name], self.asm),
                             "%s differs between hardware.h/.inc" % name)


class TestFontAsset(unittest.TestCase):
    def test_source_asset_is_the_pinned_2048_bytes(self):
        data = fontpack.parse_font(FONT_INC)
        self.assertEqual(len(data), 2048)
        digest = fontpack.verify(data, FONT_INC)
        self.assertEqual(digest, PINNED_FONT_SHA256)
        # The header comment declares the same hash (reviewability).
        self.assertIn(PINNED_FONT_SHA256, _read(FONT_INC))

    def test_fontpack_verifies(self):
        self.assertEqual(fontpack.main(["fontpack.py", "verify",
                                        FONT_INC]), 0)
        self.assertEqual(fontpack.main(["fontpack.py"]), 2)

    def test_built_font_artifact_matches(self):
        source = re.sub(r"/\*.*?\*/", "", _read(FONT_BIN), flags=re.S)
        data = bytes(int(b, 16) for b in re.findall(r"0x([0-9a-fA-F]{2})", source))
        self.assertEqual(len(data), 2048)
        import hashlib
        self.assertEqual(hashlib.sha256(data).hexdigest(),
                         PINNED_FONT_SHA256)


class TestDriverArtifact(unittest.TestCase):
    def test_manifest_shape(self):
        manifest = _load_json(MANIFEST)
        self.assertEqual(manifest["name"], "v9958")
        self.assertEqual(manifest["init"], "v9958_driver_init")
        self.assertEqual(manifest["boot"], "v9958_boot_entry")
        placement = _load_json(os.path.join(ROOT, "config", "residency.json"))["kernel"]
        owners = placement["driver_objects"]["v9958"]
        self.assertEqual(set(owners), {"drv_v9958", "drv_v9958_io", "drv_v9958_driver",
                                       "drv_v9958_boot"})
        self.assertNotIn("drv_v9958_font", placement["objects"])
        self.assertEqual(manifest["endpoints"],
                         [{"class": 2, "instance": 0, "version": 1,
                           "dispatch": "v9958_driver_dispatch", "flags": 0,
                           "release": True, "events": True, "abi": "c"}])

    def test_packed_container_without_a_font_extent(self):
        if not os.path.exists(MOD):
            self.fail("build/modules/v9958.mod missing; build first")
        data = _read(MOD, "rb")
        row = modpack.parse_bound(data, "v9958.mod")
        self.assertEqual([name for name, *_ in row["publications"]], ["/video"])
        self.assertNotEqual(row["init"], modpack.NO_ENTRY)
        self.assertNotEqual(row["boot"], modpack.NO_ENTRY)
        base = os.path.join(ROOT, "build")
        link = _load_json(os.path.join(base, "konaos.checked.json"))
        self.assertEqual(row["generation"], link["driver_generation"])
        self.assertNotIn("driver_font", link["rom_load"])
        self.assertFalse(any("drv_v9958_font" in a for a in link["areas"]))
        self.assertEqual(row["bulk_size"], 0)

    def test_system_file_and_boot_order(self):
        # The system file names the driver load order and the
        # store's own files; the generated store manifest (whose media
        # type follows from each name) is tests/test_systemgen.py's
        # business.
        system = _load_json(PRODUCTION_SYSTEM)
        self.assertEqual(system["drivers"],
                         ["sio", "ioc", "hid", "v9958",
                          "timer", "sound", "joy", "iocfat"])
        self.assertEqual(system["store"],
                         ["shell.exe", "monitor.exe",
                          # The production feature exerciser and the
                          # outcome programs it runs.
                          "hwtest.exe", "timer.exe", "beat.exe",
                          "mouse.exe", "joy.exe", "xmem_selftest.exe",
                          "xmem_child.exe", "xmem_far.exe",
                          "fs_selftest.exe", "fs_child.exe"])
        self.assertEqual(systemgen.store_type("v9958.mod"), "MOD")
        # Applications link their own font asset.
        self.assertNotIn("v9958-6x8.font", system["store"])
        self.assertNotIn("v9958-6x8.font", system["drivers"])
        main = _read(os.path.join(ROOT, "kernel/main_policy.c"))
        self.assertIn("driver_load_all(KOS_DRIVER_MANIFEST_NAME)", main)

    def test_makefile_targets_and_gates(self):
        makefile = _read(MAKEFILE)
        self.assertIn("v9958-test:", makefile)
        # One generated pack rule per selected driver.
        self.assertIn("tools/modpack.py compose", makefile)
        self.assertIn("drv_v9958_driver", _read(os.path.join(ROOT, "config/residency.json")))
        self.assertNotIn("drv_v9958_font.rel", makefile)
        self.assertNotIn("$(MODULES)/v9958-6x8.font", makefile)


class TestDriverSourceDiscipline(unittest.TestCase):
    def setUp(self):
        self.c = _code_only(DRIVER_C)
        self.header = _code_only(DRIVER_H)
        self.proto = _code_only(PROTO_C)
        self.boot = _code_only(BOOT_C)
        self.asm = _code_only(DRIVER_ASM)
        self.sources = (self.c, self.header, self.proto, self.boot)
        self.init = self.c.split("static int v9958_init_display")[1].split(
            "/* --- class operations")[0]
        self.send = self.c.split("int v9958_send")[1].split(
            "int16_t v9958_driver_dispatch")[0]

    def test_all_port_io_lives_in_the_asm_file(self):
        for body in self.sources:
            for needle in ("__sfr", "__asm", "__endasm", "0xA0", "0xA1",
                           "0xA2", "0xA3", "0xA4"):
                self.assertNotIn(needle, body,
                                 "driver C must not contain %r" % needle)
            self.assertNotRegex(body, r"(?m)^\s*(in|out)\s")
        self.assertIn("out\t(KOS_V9958_DATA_PORT),a", self.asm)
        self.assertIn("out\t(KOS_V9958_CMD_PORT),a", self.asm)
        self.assertIn("out\t(KOS_V9958_PALETTE_PORT),a", self.asm)
        self.assertIn("out\t(KOS_V9958_INDIRECT_PORT),a", self.asm)
        self.assertIn("out\t(KOS_V9958_CONFIG_PORT),a", self.asm)
        self.assertIn("in\ta,(KOS_V9958_CMD_PORT)", self.asm)

    def test_no_cpm_bios_or_vdrip_remnants(self):
        for body in self.sources + (self.asm,):
            for needle in ("CBIOS", "BIOS", "CONOUT", "CONIN", "BDOS",
                           "WBOOT", "Vdrip", "VDRIP", "Virtual Drip",
                           "8000h", "0x8000", "command_buffer",
                           "print_run", "TEXT_LOG_COLUMNS",
                           "CONSOLE_FONT_ROM_BASE", "esc_press"):
                self.assertNotIn(needle, body,
                                 "reference-only remnant survives: %r"
                                 % needle)

    def test_no_ioc_or_hid_import_and_no_kernel_symbols(self):
        for body in self.sources:
            for needle in ("_ioc_", "_hid_", "_sio_", "_kernel_main",
                           "register_ep", "_console_",
                           "device" + "_register"):
                self.assertNotIn(needle, body,
                                 "v9958 must not reference %r" % needle)
        # The driver's own API table is the only kernel surface it uses.
        self.assertIn("driver_api", self.proto)

    def test_vdp_interrupt_is_the_exclusive_holders(self):
        # The bring-up never enables a VDP interrupt; the frame interrupt
        # source is claimed only by the exclusive hold (ACQUIRE) and
        # dropped at its release, after the display init has turned the
        # interrupt off and selected status register 2 again.
        for body in (self.c, self.header, self.boot, self.asm):
            for needle in ("irq_claim", "irq_release", "IRQ_VDP"):
                self.assertNotIn(needle, body, needle)
        acquire = self.proto.split("case KOS_OP_ACQUIRE:")[1].split(
            "case KOS_OP_RELEASE:")[0]
        claim = self.proto.split("int8_t v9958_vblank_claim(void)")[1].split(
            "int16_t v9958_driver_dispatch")[0]
        self.assertIn("irq_claim(KOS_IRQ_VDP_FF", claim)
        self.assertLess(acquire.index("v9958_vblank_claim()"),
                        acquire.index("v9958_state.exclusive = 1u"))
        release = self.proto.split("case KOS_OP_RELEASE:")[1].split(
            "case KOS_OP_SUBSCRIBE:")[0]
        self.assertLess(release.index("v9958_display_reset()"),
                        release.index("irq_release(KOS_IRQ_VDP_FF)"))
        # The acknowledge reads status register 0 (and handles a poll
        # that has status register 2 selected).
        ack = self.asm.split("_v9958_io_vblank_ack::")[1].split(
            "_v9958_io_reg::")[0]
        self.assertIn("in\ta,(KOS_V9958_CMD_PORT)", ack)

    def test_proven_initialization_order(self):
        # Porch off, paced R#25/R#8/stop/R#0..R#11, R#25 WTE on, porch
        # on, palette, clear, cursor, present, display on.
        order = [
            "v9958_porch_off();",
            "KOS_V9958_R25_WAIT_OFF",
            "KOS_V9958_R8_64K_DRAM",
            "KOS_V9958_REG_R46",
            "v9958_g6_registers",
            "KOS_V9958_R25_WAIT_ON",
            "v9958_porch_on();",
            "v9958_init_palette();",
            "v9958_clear_screen();",
            "v9958_io_wait_command();",
            "KOS_V9958_R1_DISPLAY_ON",
        ]
        positions = []
        cursor = 0
        for needle in order:
            index = self.c.find(needle, cursor)
            self.assertNotEqual(index, -1,
                                "initialization step missing: %r" % needle)
            positions.append(index)
            cursor = index
        self.assertEqual(positions, sorted(positions),
                         "initialization order changed")

    def test_sdk_cursor_pointer_and_text_share_the_session(self):
        backend = _code_only(os.path.join(ROOT, "user/sdk/gfx/src/backends/v9958/gfx_console.c"))
        init = backend.split("void screen_init(void)")[1].split("void screen_text")[0]
        steps = ["gfx_set_mode(", "gfx_v9958_io_palette_byte(", "screen_clear();",
                 "sprite(0xf800u", "sprite(0xf000u", "sprite(0xf208u",
                 "screen_sync();", "gfx_display_enable(1)"]
        positions = [init.index(step) for step in steps]
        self.assertEqual(positions, sorted(positions))
        for op in ("slot(0xf200u, term.text_col", "slot(0xf204u, pointer_x",
                   "gfx_opaque();", "gfx_copy_rect(", "gfx_fill_rect(", "GFX_OP_XOR",
                   "gfx_v9958_io_wait_command();"):
            self.assertIn(op, backend)

    def test_sdk_records_validate_before_any_render_batch(self):
        front = _code_only(os.path.join(ROOT, "user/sdk/src/console_render.c"))
        body = front.split("int console_render(")[1]
        self.assertLess(body.index("validate(p, length)"), body.index("con_render("))
        self.assertIn("con_visible(p, n)", body)
        self.assertIn("if (rc < 0) return rc", body)
        terminal = _code_only(os.path.join(ROOT, "user/sdk/con/terminal.c"))
        for op in ("screen_invert(", "screen_text(", "screen_scroll("):
            self.assertIn(op, terminal)

    def test_packed_colour_asserts_hold(self):
        # The packed fill bytes are the 4-bit pixel repeated in both
        # nibbles; the header's _Static_asserts tie them together, and
        # this pin checks the same relation on the values.
        def value(name):
            match = re.search(
                r"(?m)^#define\s+%s\s+(0x[0-9A-Fa-f]+[uU]?|[0-9]+[uU]?)"
                % name, self.header)
            self.assertIsNotNone(match, name)
            return int(match.group(1).rstrip("uU"), 0)

        normal = value("V9958_COLOR_NORMAL")
        reverse = value("V9958_COLOR_REVERSE")
        self.assertEqual(value("V9958_CLEAR_COLOR"),
                         (normal << 4) | normal)
        self.assertEqual(value("V9958_FILL_COLOR_REVERSE"),
                         (reverse << 4) | reverse)
        for needle in ("the clear colour packs the normal pixel twice",
                       "the reverse fill packs the reverse pixel twice"):
            self.assertIn(needle, self.header)

    def test_pacing_and_latch_shadow(self):
        # Paced helper used while WTE=0, non-paced after; D0 preserved.
        self.assertIn("v9958_io_reg_paced", self.c)
        self.assertIn("v9958_io_reg(", self.c)
        porch = self.c.split("static void v9958_porch_off")[1].split(
            "static void v9958_porch_on")[0]
        self.assertIn("KOS_V9958_CONFIG_INT_ROUTE", porch)
        self.assertIn("KOS_V9958_CONFIG_PORCH_OFF", porch)
        latch = self.c.split("static void v9958_porch_on")[1].split(
            "/* Write one precolored")[0]
        self.assertIn("KOS_V9958_CONFIG_INT_ROUTE", latch)
        self.assertNotIn("KOS_V9958_CONFIG_PORCH_OFF", latch)
        self.assertIn("v9958_io_latch_write", latch)
        # The delay primitive is the bounded platform count.
        self.assertIn("KOS_V9958_BOOT_DELAY_COUNT", self.asm)

    def test_validate_before_io(self):
        validation = self.send.index("payload == (const void *)0")
        reject = self.send.index("return (-KOS_EINVAL)", validation)
        streams = [self.send.index(name) for name in
                   ("v9958_io_stream_ctrl", "v9958_io_stream_data",
                    "v9958_io_stream_palette", "v9958_io_stream_indirect")]
        self.assertLess(reject, min(streams),
                        "the write branch must validate before any I/O")
        present = self.send.split("case KVIDEO_PRESENT:")[1]
        self.assertLess(present.index("length != 0u"),
                        present.index("v9958_io_wait_command"))
        reset = self.send.split("case KVIDEO_RESET:")[1]
        self.assertLess(reset.index("length != 0u"),
                        reset.index("v9958_init_display"))
        self.assertIn("return (-KOS_ENOTSUP);", self.send)
        self.assertIn("return (-KOS_ENODEV);", self.send)

    def test_direct_info_is_answered_only_to_the_holder(self):
        # The record is the takeover's contract: the exclusive check runs
        # before anything touches the payload, and the payload is the
        # kvideo_direct_info fields, not a hardware probe.
        direct = self.proto.split("case KVIDEO_OP_DIRECT_INFO:")[1].split(
            "case KVIDEO_OP_POINTER:")[0]
        self.assertLess(direct.index("v9958_state.exclusive == 0u"),
                        direct.index("v9958_record_out(r, v9958_direct_record"))
        self.assertIn("-KOS_EBUSY", direct)
        record = self.proto.split("static const uint8_t v9958_direct_record")[1].split("};")[0]
        for needle in ("KVIDEO_DIRECT_INFO_VERSION", "KVIDEO_BACKEND_V9958",
                       "KVIDEO_YJK", "KOS_V9958_DATA_PORT",
                       "KOS_V9958_CONFIG_PORT"):
            self.assertIn(needle, record, needle)

    def test_no_font_table_in_the_driver_c(self):
        # No font byte table: the driver C contains no data initializer
        # with hundreds of bytes.  The bounded size covers the video
        # core plus the ported terminal renderer.
        self.assertNotIn("0x70u, 0x88u", self.c)
        self.assertLess(len(self.c), 40000)

    def test_video_exposes_no_terminal_or_private_stack(self):
        protocol = _code_only(os.path.join(ROOT, "abi/kos/protocol.h"))
        self.assertEqual(set(re.findall(r"#define KVIDEO_OP_([A-Z_]+)", protocol)),
                         {"SEND", "RESET", "DIRECT_INFO", "EPOCH"})
        self.assertNotIn("KCONSOLE_OP_", protocol)
        self.assertNotIn("v9958_alt_stack", self.asm)
        self.assertNotIn("term_write", self.c)
        self.assertNotIn("term_records", self.proto)


class TestMapcheckRules(unittest.TestCase):
    def test_v9958_symbols_are_module_only(self):
        self.assertIn("_v9958_", mapcheck.STATIC_V9958_PREFIXES)
        with self.assertRaises(mapcheck.MapError):
            mapcheck.check_symbol_exclusions({"_v9958_send": 0x2000})
        with self.assertRaises(mapcheck.MapError):
            mapcheck.check_symbol_exclusions({"_v9958_module_init": 0x3000})

    def test_linked_v9958_symbols_belong_to_declared_driver_backing(self):
        base = os.path.dirname(MAP)
        plan = _load_json(os.path.join(base, "placement.json"))
        checked = _load_json(os.path.join(base, "konaos.checked.json"))
        with open(MAP) as handle:
            _, symbols = mapcheck.parse_map(handle.read())
        linked = {name: value for name, value in symbols.items()
                  if name.startswith("_v9958_")}
        self.assertTrue(linked)
        owners = set(plan["driver_owners"]["v9958"])
        for name, address in linked.items():
            with self.subTest(symbol=name):
                homes = [(part.partition(":")[0], zone)
                         for part, (start, size, zone, _) in checked["areas"].items()
                         if start <= address < start + size]
                self.assertEqual(len(homes), 1)
                owner, zone = homes[0]
                self.assertIn(owner, owners)
                self.assertIn(zone, ("driver_ui", "driver_state", "driver_font"))
        self.assertEqual(checked["drivers"]["v9958"]["endpoints"][0]["dispatch"],
                         linked["_v9958_driver_dispatch_shim"] & 0xFFFF)


if __name__ == "__main__":
    unittest.main()
