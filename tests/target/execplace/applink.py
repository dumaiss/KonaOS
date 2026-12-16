#!/usr/bin/env python3
"""Real-application link proof for Zephyr-80 placement (test-only).

    applink.py APP OUTDIR OUTPUT.json [LAYOUT]

APP is kedit or kc; LAYOUT is `declared` (the default: the layout
below) or `auto` (the plain program, no declaration: the placer's own
plan).  The application's existing objects and SDK libraries are read in
place (its link script); everything written goes to OUTDIR: a copy of the
link script with absolute paths, the placement, the linked IHX and map,
the manifest and the packed container.  The real tools run: the placer
(tools/exeplace.py placed_link), sdldz80, tools/exemanifest.py and
tools/exepack.py (format 4, every loader check).

The runtime the link carries is the executable-zone one at its measured
size (build-transitions-test/exec/proof.json sdk.runtime.new: 287 code, 81 data): a
stand-in object defines kos_vcall and ___sdcc_bcall_ehl with those sizes,
so the accepted far-window members (vcall.rel, bcall.rel) are not
linked.  Members an application still names through the old manual API
(xmemgate.rel, seg.rel) stay linked: an overcount, listed in the output.

West of House links with `mapped_story_run` in its own module: the story
callbacks stay permanent (PERMANENT=) without pulling the VM core.  The
split is compiled here, into OUTDIR, from the application's source with
its own flags; the application tree is not written.
"""

import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import exemanifest  # noqa: E402
import exepack  # noqa: E402
import exeplace  # noqa: E402

RUNTIME_CODE, RUNTIME_DATA = 287, 81
APPS = {
    "kedit": {
        "cwd": os.path.join(ROOT, "UserSoftware", "KonaEdit"),
        "lk": "build/user/kedit/kedit.lk",
        "old": "build/user/kedit/place/placement.txt",
        "stack": 1024, "stack_top": 0xE000, "zones": "exec=4+2/code",
        "overlays": "home@exec:far1@exec",
        "declared": ["libtui.lib(tui_mouse.rel)"], "permanent": [],
        "pins": {}, "map": {"home": "home", "far1": "far1"},
    },
    "kc": {
        "cwd": os.path.join(ROOT, "UserSoftware", "KonaCommander"),
        "lk": "build/user/kc/kc.lk",
        "old": "build/user/kc/place/placement.txt",
        "stack": 896, "stack_top": 0xE000, "zones": "exec=4+2/code",
        "overlays": "home@exec:far1@exec",
        "declared": ["libtui.lib(tui_mouse.rel)"], "permanent": [],
        "pins": {"libtui.lib(tui_mouse.rel)": "permanent",
                 "libtui.lib(tui_key.rel)": "permanent",
                 "libkos.lib(key.rel)": "permanent"},
        "map": {"home": "home", "far1": "far1"},
    },
}


def old_zones(cfg):
    """The accepted placement's zone of each code unit (placement.txt)."""
    zone, out = None, {}
    with open(os.path.join(cfg["cwd"], cfg["old"])) as handle:
        for line in handle:
            head = line.split(":")[0]
            if not line.startswith(" ") and head in (
                    "resident", "home", "far1", "far2", "far3", "far4"):
                zone = head
                continue
            parts = line.split()
            if zone and len(parts) >= 3 and parts[0].isdigit() and \
                    parts[1] == "code":
                out[parts[2]] = zone
    return out


def runtime(outdir):
    src = os.path.join(outdir, "kos_rt.asm")
    with open(src, "w") as handle:
        handle.write("\t.module kos_rt\n\t.area _CODE\nkos_vcall::\n"
                     "___sdcc_bcall_ehl::\n\t.ds %d\n\t.area _DATA\n"
                     "\t.ds %d\n" % (RUNTIME_CODE, RUNTIME_DATA))
    subprocess.run(["sdasz80", "-o", os.path.join(outdir, "kos_rt.rel"),
                    src], check=True, stdout=subprocess.DEVNULL)
    return os.path.join(outdir, "kos_rt.rel")


def link_script(cfg, outdir):
    """The application's link script with absolute paths, the runtime
    stand-in after crt0."""
    objects, libraries, _bases = exeplace.parse_link_script(
        os.path.join(cfg["cwd"], cfg["lk"]))
    objects = [p if os.path.isabs(p) else os.path.join(cfg["cwd"], p)
               for p in objects]
    libraries = [p if os.path.isabs(p) else os.path.join(cfg["cwd"], p)
                 for p in libraries]
    objects.insert(1, runtime(outdir))
    lk = os.path.join(outdir, "app.lk")
    with open(lk, "w") as handle:
        handle.write("\n".join(
            ["-n", "-m", "-w", "-i %s" % os.path.join(outdir, "app.ihx"),
             "-b _KOS_SDK_DATA = 0x0100", "-b _CODE = 0x015D"] + objects +
            ["-l %s" % lib for lib in libraries] + ["-e"]) + "\n")
    return lk, objects


def by_name(objects, name):
    for path in objects:
        if os.path.basename(path) == name:
            return path
    raise SystemExit("no object %s" % name)


def main(argv):
    app, outdir, output = argv[1], os.path.abspath(argv[2]), argv[3]
    layout = argv[4] if len(argv) > 4 else "declared"
    cfg = APPS[app]
    os.makedirs(outdir, exist_ok=True)
    lk, objects = link_script(cfg, outdir)
    permanent = set([by_name(objects, "kos_rt.rel")])
    pins = {}
    zones, overlays = "", ""
    if layout == "declared":
        permanent.update(by_name(objects, n) for n in cfg["permanent"])
        pins.update(cfg["pins"])
        zones, overlays = cfg["zones"], cfg["overlays"]
        for origin, zone in old_zones(cfg).items():
            if zone == "resident":
                continue
            key = origin if ".lib(" in origin else by_name(
                objects, os.path.basename(origin))
            pins[key] = cfg["map"][zone]
    else:
        permanent.update(by_name(objects, n) for n in cfg["permanent"])
    stack_top = cfg["stack_top"] if layout == "declared" else 0xE000
    place = os.path.join(outdir, "place")
    result = {"app": app, "layout": layout}
    try:
        placement = exeplace.placed_link(
            lk, place, cfg["stack"], permanent, pins,
            set(cfg["declared"]), exeplace.HEADROOM,
            exepack.parse_zones(zones), overlays, "", stack_top)
    except (exeplace.PlaceError, exepack.ExeError) as exc:
        result.update({"fits": False, "error": str(exc)})
        with open(output, "w") as handle:
            json.dump(result, handle, indent=1)
        print("%s %s: does not fit\n%s" % (app, layout, exc))
        return 1
    subprocess.run(["sdldz80", "-f", os.path.join(place, "placed.lk")],
                   check=True, cwd=outdir, stdout=subprocess.DEVNULL)
    manifest = exemanifest.build_manifest(
        os.path.join(outdir, "app.map"), "%s.exe" % app, "kos_entry",
        cfg["stack"], "kos_scratch:16", "app.ihx", None,
        os.path.join(place, "placement.json"), None, stack_top)
    mpath = os.path.join(outdir, "app.json")
    with open(mpath, "w") as handle:
        json.dump(manifest, handle, indent=1)
    report = exepack.pack(mpath, os.path.join(outdir, "%s.exe" % app))
    objs, libs, _bases = exeplace.parse_link_script(lk)
    modules, _undefined = exeplace.resolve(objs, libs, ("kos_vcall",))
    old_api = {m.origin: m.code_size() + m.data_size() for m in modules
               if m.origin in ("libkos.lib(xmemgate.rel)",
                               "libkos.lib(seg.rel)", "libkos.lib(vcall.rel)",
                               "libkos.lib(bcall.rel)")}
    result.update({
        "fits": True, "declaration": placement["declaration"],
        "stack": report["stack"],
        "runs": [{k: r[k] for k in ("start", "end", "code", "const", "data",
                                    "room")} for r in placement["runs"]],
        "segments": [{k: s[k] for k in ("id", "name", "kind", "zone_name",
                                        "base", "width", "image", "bss",
                                        "room")} for s in
                     placement["segments"]],
        "veneers": len(placement["veneers"]),
        "veneer_bytes": exeplace.VENEER_BYTES * len(placement["veneers"]),
        "fixed": placement["fixed"],
        "image": report["image"], "bss": report["bss"],
        "exe": {"size": report["size"], "sha256": report["sha256"]},
        "streams": {s["name"]: s["sha256"] for s in report["segments"]},
        "rows": len(report["segments"]),
        "views": len([s for s in report["segments"] if s["kind"] == "CODE"]),
        "runtime_standin": {"code": RUNTIME_CODE, "data": RUNTIME_DATA},
        "old_api_members_still_linked": old_api,
    })
    with open(output, "w") as handle:
        json.dump(result, handle, indent=1)
        handle.write("\n")
    print("%s %s: fits; image %d + BSS %d, stack %04Xh-%04Xh, %d veneers"
          % (app, layout, report["image"]["size"], report["bss"]["size"],
             report["stack"]["base"], report["stack"]["top"] - 1,
             result["veneers"]))
    for run in result["runs"]:
        print("  permanent %04Xh-%04Xh code %d const %d data %d room %d"
              % (run["start"], run["end"] - 1, run["code"], run["const"],
                 run["data"], run["room"]))
    for seg in result["segments"]:
        print("  segment %d %-5s %s %04Xh: %d + %d of %d, room %d"
              % (seg["id"], seg["name"], seg["kind"], seg["base"],
                 seg["image"], seg["bss"], seg["width"], seg["room"]))
    print("  rows %d, views %d, old API members linked: %s"
          % (result["rows"], result["views"], ", ".join(
              "%s %d B" % kv for kv in sorted(old_api.items())) or "none"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
