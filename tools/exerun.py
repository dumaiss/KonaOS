#!/usr/bin/env python3
"""Run a packed program in the Zephyr-80 emulator (`make run`).

Stages the program and its assets into a card folder under valid 8.3
names, starts MAME's zephyr80 machine on the chosen KonaOS image with that
folder as the card and the `konaos` plugin loaded, and hands the plugin a
session: wait for the shell prompt on the console, type
`/fs/<NAME>.EXE [args]`, and report the screen lines the program printed
once the prompt returns. Use a shell-first validation image for this
workflow. Keep its matching map for separate debugger work.

The emulator is a separate tool: this helper looks for it only when it
runs, and names what is missing (the binary, the image, the plugin).  The
plugin ships with the emulator, in the `plugins/` directory beside the
MAME binary; `--plugins` names another directory holding `konaos/`.
`--mame` may name the emulator bundle's directory instead of a binary: its
`mamepbitz`, `plugins/` and `konaos.bin` are then the defaults.

Usage:
    exerun.py --exe build/user/NAME.exe --card DIR --rundir DIR
              --mame MAME --flash IMAGE
              [--plugins DIR] [--asset SRC[=NAME]]... [--args TEXT]
              [--mame-args TEXT] [--exit]
              [--timeout SECONDS] [--prompt TEXT]

Exit status: 0 when MAME ended normally (with --exit: when the program
returned to the prompt), 2 for a missing or invalid input, otherwise 1.
"""

import argparse
import os
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

from fontpack import FontError, parse_font, verify

# The 8.3 characters a card name may hold (FAT short names, upper case).
NAME_CHARS = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'()-@^_`{}~")

PLUGIN = "konaos"


class RunError(Exception):
    """Runner input/session refusal reported as CLI status 2; Exception message state."""
    pass


def short_name(name):
    """Return uppercase filtered/truncated FAT 8.3 name derived from name text.

    Split at the last dot, retain NAME_CHARS, truncate base to eight and
    extension to three. Raise RunError if base becomes empty. No file access."""
    base, dot, ext = name.upper().rpartition(".")
    if not dot:
        base, ext = ext, ""
    base = "".join(c for c in base if c in NAME_CHARS)[:8]
    ext = "".join(c for c in ext if c in NAME_CHARS)[:3]
    if not base:
        raise RunError("%r has no characters a card name can use" % name)
    return base + ("." + ext if ext else "")


def staging(program, assets):
    """Return validated (source Path,card_name) pairs for program and assets.

    program is packed EXE path; assets is borrowed SRC or SRC=NAME text list.
    Derive program stem with .EXE and filtered asset basenames; explicit NAME
    must already be valid except case. Raise RunError for absent sources,
    invalid explicit names or colliding normalized card names. Paths are only
    checked, not copied or container-validated; input list remains unchanged."""
    plan = [(Path(program), short_name(Path(program).stem + ".exe"))]
    for asset in assets:
        source, sep, name = asset.partition("=")
        source = Path(source)
        name = name if sep else source.name
        card = short_name(name)
        if sep and card != name.upper():
            raise RunError("asset name %r is not a valid 8.3 name (it would be %s)"
                           % (name, card))
        plan.append((source, card))
    seen = {}
    for source, card in plan:
        if not source.is_file():
            raise RunError("%s is missing" % source)
        if card in seen:
            raise RunError("%s and %s would both be %s on the card"
                           % (seen[card], source, card))
        seen[card] = source
    return plan


BUNDLE_MAME = "mamepbitz"
BUNDLE_FLASH = "konaos.bin"
TOOLS = Path(__file__).resolve().parent
FONT_NAME = "font_cp850_6x8.inc"
FLASH_SIZE = 512 * 1024


def console_font(flash, mame_args):
    """Return the canonical glyph bytes when present in the selected Mk2 flash.

    Keep caller flash and autoboot settings in control. Read the SDK font
    asset or its in-tree source. An incompatible image leaves native plugin
    decoding in control. A malformed font source raises RunError."""
    caller_options = {argument.split("=", 1)[0].lstrip("-")
                      for argument in mame_args if argument.startswith("-")}
    if caller_options.intersection({"flash", "flash1", "noflash",
                                    "autoboot_script", "script",
                                    "autoboot_command", "ab",
                                    "autoboot_delay"}):
        return None
    with flash.open("rb") as source:
        image = source.read(FLASH_SIZE + 1)
    if len(image) != FLASH_SIZE:
        return None
    asset = TOOLS / FONT_NAME
    if not asset.is_file():
        asset = TOOLS.parent / "drivers/v9958/assets" / FONT_NAME
    try:
        glyphs = parse_font(asset)
        verify(glyphs, asset)
    except (FontError, OSError) as exc:
        raise RunError(str(exc)) from exc
    return glyphs if glyphs in image else None


def find_mame(mame):
    """Return executable Path from mame path, PATH name or bundle directory.

    A directory selects mamepbitz inside it; explicit paths require a regular
    executable file. Raise RunError if not found. Checks filesystem/PATH only;
    does not start MAME or validate its supported machine."""
    if os.path.isdir(mame):
        mame = os.path.join(mame, BUNDLE_MAME)
    if os.sep in mame or (os.altsep and os.altsep in mame):
        path = Path(mame)
        if path.is_file() and os.access(path, os.X_OK):
            return path
    else:
        found = shutil.which(mame)
        if found:
            return Path(found)
    raise RunError(
        "the emulator %r is not found: set KOS_MAME to the zephyr80 MAME "
        "binary (built in the Zephyr-80 checkout's Code/MODERN/Emulator/mame "
        "with `make SUBTARGET=pbitz`), or to the emulator bundle's directory" % mame)


def find_plugins(mame, plugins):
    """Return plugins directory containing konaos/init.lua, or raise RunError.

    Use explicit plugins path when truthy, otherwise real mame binary's sibling
    plugins directory. Reads existence metadata only; no Lua is executed."""
    directory = Path(plugins) if plugins else Path(os.path.realpath(mame)).parent / "plugins"
    if not (directory / PLUGIN / "init.lua").is_file():
        raise RunError("the %s MAME plugin is not in %s: set KOS_MAME_PLUGINS to "
                       "the directory holding %s/" % (PLUGIN, directory, PLUGIN))
    return directory


def write_session(path, conf):
    """Write tab-separated conf key/value pairs to path; return None.

    conf is borrowed ordered text pairs. Reject value tabs/newlines with
    RunError before opening output. Keys are not checked; path's parent must
    exist. OSError propagates and writes may truncate; no atomic replacement."""
    lines = []
    for key, value in conf:
        if "\n" in value or "\t" in value:
            raise RunError("%s %r holds a tab or a line break" % (key, value))
        lines.append("%s\t%s\n" % (key, value))
    Path(path).write_text("".join(lines))


def main(argv):
    """Stage files, write a session and run external MAME for argv without program name.

    Return 2 with stderr for RunError during setup, 1 for MAME nonzero exit or
    --exit without a 'ran' result, otherwise 0. Argparse exits 2. Other I/O,
    shlex and process errors propagate. Emulator/plugin/ROM are external inputs;
    no hardware acceptance follows from this runner.
    Side effects:
        Create card/rundir and overwrite staged 8.3 files and session. Write
        fallback glyph bytes when applicable. Remove old result.txt before
        launch. MAME owns cfg/nvram/state/snapshot/capture outputs.
    Algorithm:
        Validate staging and emulator/image/plugin prerequisites first.
        Select optional console decoder compatibility for the exact flash.
        Copy files and construct absolute session paths.
        Publish session, clear prior result, then launch synchronously with
        KONAOS_SESSION in a copied environment. Inspect exit/result only after
        subprocess completion; without --exit, normal MAME exit suffices.

    See docs/development.md for supported make-run prerequisites."""
    parser = argparse.ArgumentParser(prog="exerun.py", description=__doc__.splitlines()[0])
    parser.add_argument("--exe", required=True, help="the packed program")
    parser.add_argument("--card", required=True, help="the card folder the program is staged into")
    parser.add_argument("--rundir", required=True, help="the session, capture and MAME directories")
    parser.add_argument("--mame", default="", help="the MAME binary (path or name on PATH)")
    parser.add_argument("--flash", default="", help="the KonaOS flash image")
    parser.add_argument("--plugins", default="", help="the directory holding the konaos plugin")
    parser.add_argument("--asset", action="append", default=[], help="SRC or SRC=NAME to stage beside the program")
    parser.add_argument("--args", default="", help="the program's command-line arguments")
    parser.add_argument("--mame-args", default="", help="extra MAME options")
    parser.add_argument("--exit", action="store_true", help="end MAME once the program has returned")
    parser.add_argument("--timeout", default="60", help="emulated seconds for the prompt and the program")
    parser.add_argument("--prompt", default="/> ", help="the shell prompt at the card root")
    args = parser.parse_args(argv)

    # Phase 1: Validate source mapping and external emulator/image/plugin inputs.
    try:
        plan = staging(args.exe, [a for a in args.asset if a])
        bundle = Path(args.mame) if args.mame and os.path.isdir(args.mame) else None
        flash_name = args.flash or (str(bundle / BUNDLE_FLASH) if bundle else "")
        if not flash_name:
            raise RunError("set KOS_FLASH to the KonaOS flash image to run (konaos.bin)")
        flash = Path(flash_name).resolve()
        if not flash.is_file():
            raise RunError("the flash image %s is missing" % flash)
        mame = find_mame(args.mame or "mamepbitz")
        plugins = find_plugins(mame, args.plugins)
        mame_args = shlex.split(args.mame_args)
        glyphs = console_font(flash, mame_args)
        # Phase 2: Stage card files, then publish the plugin session.
        card = Path(args.card)
        card.mkdir(parents=True, exist_ok=True)
        for source, name in plan:
            shutil.copyfile(source, card / name)
        rundir = Path(args.rundir)
        rundir.mkdir(parents=True, exist_ok=True)
        font = rundir / "console-font.bin"
        if glyphs is not None:
            font.write_bytes(glyphs)
        command = "/fs/" + plan[0][1] + (" " + args.args if args.args else "")
        session = [("command", command), ("prompt", args.prompt), ("timeout", args.timeout),
                   ("capture", str((rundir / "console.txt").resolve())),
                   ("result", str((rundir / "result.txt").resolve())), ("exit", "1" if args.exit else "0")]
        write_session(rundir / "session", session)
    except RunError as exc:
        print("exerun: %s" % exc, file=sys.stderr)
        return 2

    # Phase 3: Invalidate stale result before launching MAME synchronously.
    result = rundir / "result.txt"
    if result.exists():
        result.unlink()
    cmd = [str(mame), "zephyr80", "-flash", str(flash), "-carddir", str(card.resolve()),
           "-pluginspath", str(plugins.resolve()), "-plugin", PLUGIN, "-skip_gameinfo",
           "-cfg_directory", str(rundir / "cfg"), "-nvram_directory", str(rundir / "nvram"),
           "-state_directory", str(rundir / "sta"), "-snapshot_directory", str(rundir / "snap")]
    env = dict(os.environ)
    session_path = str((rundir / "session").resolve())
    if glyphs is not None:
        # Defer the stock session until the adapter has installed the font reader.
        cmd += ["-autoboot_script", str(TOOLS / "exerun-font.lua"), "-autoboot_delay", "0"]
        env.pop("KONAOS_SESSION", None)
        env["KONAOS_SDK_SESSION"] = session_path
        env["KONAOS_CONSOLE_FONT"] = str(font.resolve())
    else:
        env["KONAOS_SESSION"] = session_path
    cmd += mame_args
    print("exerun: staged %s in %s" % (", ".join(name for _, name in plan), card))
    print("exerun: %s" % " ".join(shlex.quote(c) for c in cmd))
    sys.stdout.flush()
    code = subprocess.run(cmd, env=env).returncode
    # Phase 4: Judge the completed process and, when requested, prompt return.
    status = result.read_text().splitlines() if result.exists() else []
    if status:
        print("exerun: %s: %s" % (status[0], status[1] if len(status) > 1 else ""))
    if code != 0:
        print("exerun: MAME exited with status %d" % code, file=sys.stderr)
        return 1
    if args.exit and (not status or status[0] != "ran"):
        print("exerun: the program did not return to the prompt (%s)"
              % (status[0] if status else "no result"), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
