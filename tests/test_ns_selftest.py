"""Host checks for the namespace acceptance image.

Pins the structural facts the `ns-selftest` image, its client program and
its replay depend on, without booting anything:

  - the build wiring (target, image names, the system file's driver set
    and boot program);
  - the pinned ABI: the four syscall numbers, the argument blocks and the
    namespace entry in abi/kos/object.h, the 8-bit protocol types, the two
    standard handle numbers;
  - the object syscall numbers;
  - the container publication table: the section's reserved-byte
    rule, the 20-byte record, the packer's parse/plan/emit and the four
    packed containers of the image (ABI byte, names, protocol types and
    host-resolved endpoint numbers);
  - the image's driver manifests and store, and `drivers.man` holding
    one 24-byte record per loaded image in load order;
  - the residency classification: the namespace objects are production
    `cold` code, so every image links them;
  - the SDK: the bind/unbind/ns_enum/chdir/getcwd wrappers and the gate
    blocks every program links.

Run with: `python3 -m unittest tests.test_ns_selftest`.
"""

import json
import os
import re
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "tests"))

import modpack  # noqa: E402
import romfspack  # noqa: E402

MAKEFILE = os.path.join(ROOT, "Makefile")
OBJECT_ABI = os.path.join(ROOT, "abi", "kos", "object.h")
DRIVER_HEADER = os.path.join(ROOT, "formats", "include", "mod.h")
PACKER = os.path.join(ROOT, "tools", "modpack.py")
RESIDENCY = os.path.join(ROOT, "config", "residency.json")
SDK_HEADER = os.path.join(ROOT, "user", "sdk", "include", "kos", "ipc.h")
SDK_SOURCE = os.path.join(ROOT, "user", "sdk", "src", "ipc.c")
SDK_GATE = os.path.join(ROOT, "user", "sdk", "src", "nsgate.asm")
EXE_MK = os.path.join(ROOT, "user", "sdk", "exe.mk")
# The generic exe_program rule.
RULE_MK = os.path.join(ROOT, "mk", "kos.mk")
CLIENT = os.path.join(ROOT, "tests", "ns", "ns.c")
CHILD = os.path.join(ROOT, "tests", "ns", "nschild.c")
SYSTEM_JSON = os.path.join(ROOT, "systems", "ns.json")
# The selected drivers' manifests: the production SIO, IOC and IOC-FAT
# drivers plus the image's own synthetic publisher.
DRIVER_MANIFESTS = {
    "sio": os.path.join(ROOT, "drivers", "sio", "sio.json"),
    "ioc": os.path.join(ROOT, "drivers", "ioc", "ioc.json"),
    "iocfat": os.path.join(ROOT, "drivers", "iocfat", "iocfat.json"),
    "nsdev": os.path.join(ROOT, "tests", "ns", "manifests", "nsdev.json"),
}
NSDEV = os.path.join(ROOT, "tests", "target", "ns", "nsdev.asm")

IMAGE_SUBDIR = os.path.join(ROOT, "build-ns-selftest")
PROD_SUBDIR = os.path.join(ROOT, "build")
MODULE_DIR = os.path.join(IMAGE_SUBDIR, "sys", "modules")

# The syscall numbers and the protocol types abi/kos/object.h pins.
SYSCALLS = {"KOS_SYSCALL_BIND": "0x06u", "KOS_SYSCALL_UNBIND": "0x08u",
            "KOS_SYSCALL_NS_ENUM": "0x09u", "KOS_SYSCALL_NS_OP": "0x13u"}
TYPES = {"KOS_TYPE_SERIAL": "1u", "KOS_TYPE_VIDEO": "2u",
         "KOS_TYPE_BLOCK": "3u", "KOS_TYPE_INPUT": "4u",
         "KOS_TYPE_IOC": "5u",
         "KOS_TYPE_FILE": "7u", "KOS_TYPE_FS": "8u",
         "KOS_TYPE_SOUND": "9u", "KOS_TYPE_TIMER": "10u",
         "KOS_TYPE_MOUSE": "11u"}
HANDLES = {"KOS_HANDLE_STDOUT": "1u", "KOS_HANDLE_STDIN": "2u",
           "KOS_HANDLE_FIRST_BOUND": "3u"}

# The publication table the four packed containers must carry: name below
# the DEVICE root, protocol type, serving endpoint (the host assigns them
# in load order: sio, ioc, iocfat, then nsdev's register
# endpoint and its C endpoint) and the provider's object identity.  IOC and
# IOC-FAT give the client the `/fs` provider (IPCS-P4).
PUBLICATIONS = {
    "sio": [("/serial/0", 1, 1, 0)],
    "ioc": [("/ioc", 5, 2, 0), ("/rtclock", 5, 2, 1)],
    "iocfat": [("/fs", 8, 3, 0)],
    "nsdev": [("/input/keyboard", 4, 4, 1), ("/video", 2, 4, 0),
              ("/nsc", 4, 5, 1)],
}
DRIVER_ORDER = ["sio", "ioc", "iocfat", "nsdev"]

# The store the image boots from, in manifest order; `drivers.man` is the
# loader's own boot manifest, one 24-byte record per loaded image.
STORE = ["sio.mod", "ioc.mod", "iocfat.mod",
         "nsdev.mod", "drivers.man", "monitor.exe", "ns.exe", "nschild.exe"]
MAN_RECORD = 24


def read(path):
    with open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read()


def symbols(map_path):
    found = {}
    with open(map_path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            match = re.match(r"\s*([0-9A-Fa-f]{4,8})\s+(\S+)(?:\s+\S+)?\s*$",
                             line)
            if match:
                found[match.group(2)] = int(match.group(1), 16)
    return found


class TestNsBuildWiring(unittest.TestCase):
    def test_makefile_has_the_acceptance_image(self):
        text = read(MAKEFILE)
        self.assertIn('ACCEPTANCE_IMAGE,ns,build-ns-selftest,ns,,-ns-selftest', text)
        self.assertIn('ns-selftest: ns-image', text)
        self.assertIn('tests.test_ns_selftest_sim', text)

    def test_makefile_selects_the_image_configuration(self):
        system = json.loads(read(SYSTEM_JSON))
        self.assertEqual(system['drivers'], ['sio', 'ioc', 'iocfat',
                                             'tests/ns/manifests/nsdev'])
        self.assertEqual(system['boot'], '/system/ns.exe')
        self.assertIn('-Itests/target/include', system['cflags'])
        plan = json.loads(read(os.path.join(IMAGE_SUBDIR, "placement.json")))
        self.assertEqual(plan["system"], "ns")
        self.assertEqual(plan["driver_order"], system["drivers"][:3] + ["nsdev"])

    def test_client_programs_exist_and_are_wired(self):
        for path in (CLIENT, CHILD, NSDEV, SYSTEM_JSON):
            self.assertTrue(os.path.exists(path), path)
        text = read(MAKEFILE)
        self.assertIn("$(call exe_program,ns,", text)
        self.assertIn("$(call exe_program,nschild,", text)
        self.assertIn("nsdev", text)


class TestNsAbi(unittest.TestCase):
    def test_object_header_pins_the_family(self):
        text = read(OBJECT_ABI)
        for name, value in SYSCALLS.items():
            self.assertRegex(text, r"#define %s\s+%s" % (name, value))
        self.assertNotRegex(text, r"#define KOS_TYPE_\w+\s+6u\b")
        for name, value in TYPES.items():
            self.assertRegex(text, r"#define %s\s+%s" % (name, value))
        for name, value in HANDLES.items():
            self.assertRegex(text, r"#define %s\s+%s" % (name, value))
        self.assertRegex(text, r"#define KOS_NS_NAME_MAX\s+24u")
        self.assertRegex(text, r"#define KOS_NS_ENTRY_SIZE\s+28u")
        self.assertRegex(text, r"#define KOS_NS_ENTRY_CONTAINER\s+0x01u")

    def test_argument_blocks_keep_their_sizes(self):
        text = read(OBJECT_ABI)
        # The static assertions are the ABI: 8-byte bind, 1-byte unbind,
        # 12-byte ns_enum and 28-byte entry with `name` at 4.
        self.assertIn("bind argument block must be 8 packed bytes", text)
        self.assertIn("unbind argument block must be 1 packed byte", text)
        self.assertIn("ns_enum argument block must be 12 packed bytes", text)
        self.assertIn("namespace entry must be 28 packed bytes", text)
        self.assertIn('__builtin_offsetof(struct kos_ns_entry, name) == 4',
                      text)
        self.assertIn('__builtin_offsetof(struct kos_bind_args, type) == 6',
                      text)
        self.assertIn('__builtin_offsetof(struct kos_ns_enum_args, cookie) '
                      '== 4', text)
        self.assertIn('__builtin_offsetof(struct kos_ns_enum_args, count) '
                      '== 10', text)

    def test_object_syscall_numbers(self):
        text = read(OBJECT_ABI)
        self.assertRegex(text, r"#define KOS_SYSCALL_BIND\s+0x06u")
        self.assertRegex(text, r"#define KOS_SYSCALL_CHDIR\s+0x0Au")
        self.assertRegex(text, r"#define KOS_SYSCALL_GETCWD\s+0x0Bu")
        # The channel call is RST 20h: the object family has no CALL.
        self.assertNotRegex(text, r"#define KOS_SYSCALL_\w+\s+0x07u")
        self.assertIn("ns_op argument block must be 10 packed bytes", text)


class TestNsContainers(unittest.TestCase):
    def test_driver_header_declares_the_native_binding(self):
        text = read(DRIVER_HEADER)
        self.assertRegex(text, r"#define MOD_HEADER_SIZE\s+16u")
        self.assertRegex(text, r"#define MOD_ENDPOINT_SIZE\s+8u")
        self.assertRegex(text, r"#define MOD_DEPENDENCY_SIZE\s+4u")
        self.assertRegex(text,
                         r"#define MOD_PUBLICATION_SIZE\s+20u")
        self.assertRegex(text,
                         r"#define MOD_MAX_PUBLICATIONS\s+12u")
        self.assertIn("bulk_size", text)
        self.assertNotIn("MOD_DRIVER_ABI_VERSION", text)

    def test_packer_emits_and_validates_the_table(self):
        text = read(PACKER)
        for token in ("PUBLICATION_SIZE = 20",
                      "PUBLICATION_NAME = 16",
                      "MAX_PUBLICATIONS = 12",
                      "publishes", "DEVICE_ROOT"):
            self.assertIn(token, text, token)
        # Grouping names are derived by the kernel, never published.
        self.assertIn("grouping", text)

    def test_manifests_declare_the_publications(self):
        expected = {
            "sio": ("/dev/serial/0", "SERIAL", 1, 0),
            "ioc": ("/dev/ioc", "IOC", 5, 0),
            "iocfat": ("/fs", "FS", 7, 0),
            "nsdev": ("/dev/input/keyboard", "INPUT", 30, 1),
        }
        for name, (path, kind, cls, obj) in expected.items():
            data = json.loads(read(DRIVER_MANIFESTS[name]))
            self.assertEqual(data["name"], name)
            self.assertEqual(len(data["publishes"]), len(PUBLICATIONS[name]))
            first = data["publishes"][0]
            self.assertEqual(first["path"], path)
            self.assertEqual(first["type"], kind)
            self.assertEqual(first["endpoint"]["class"], cls)
            self.assertEqual(first["object"], obj)

    def test_the_system_file_lists_the_images(self):
        data = json.loads(read(SYSTEM_JSON))
        self.assertEqual(data["drivers"],
                         ["sio", "ioc", "iocfat",
                          "tests/ns/manifests/nsdev"])
        self.assertEqual(data["store"], STORE[len(DRIVER_ORDER) + 1:])

    def test_packed_containers_carry_the_table(self):
        """Compare packed publication rows with endpoint order and linked generation."""
        checked = json.loads(read(os.path.join(IMAGE_SUBDIR, "konaos.checked.json")))
        for name in DRIVER_ORDER:
            path = os.path.join(MODULE_DIR, name + ".mod")
            with open(path, "rb") as handle:
                raw = handle.read()
            self.assertEqual(raw[:4], b"KDRV", name)
            parsed = modpack.parse_bound(raw, path)
            self.assertEqual(parsed["generation"], checked["driver_generation"], name)
            self.assertEqual(parsed["publications"], PUBLICATIONS[name], name)

    def test_boot_manifest_matches_the_containers(self):
        """`drivers.man` is the loader's own boot manifest: one 24-byte
        record per image, in load order."""
        path = os.path.join(IMAGE_SUBDIR, "sys", "recovery.romfs")
        if not os.path.exists(path):
            self.fail("build-ns-selftest missing; run make ns-selftest")
        with open(path, "rb") as handle:
            _header, entries = romfspack.parse_image(handle.read())
        names = [entry["name"] for entry in entries]
        self.assertEqual(names, STORE)
        manifest = next(e for e in entries if e["name"] == "drivers.man")
        data = manifest["payload"]
        self.assertEqual(len(data), MAN_RECORD * len(DRIVER_ORDER))
        for index, name in enumerate(STORE[:len(DRIVER_ORDER)]):
            record = data[index * MAN_RECORD:(index + 1) * MAN_RECORD]
            self.assertEqual(record.split(b"\x00")[0],
                             name.encode("ascii"))


class TestNsResidency(unittest.TestCase):
    def test_namespace_uses_the_same_provider_in_both_images(self):
        for directory in (PROD_SUBDIR, IMAGE_SUBDIR):
            plan = json.loads(read(os.path.join(directory, "placement.json")))
            link = json.loads(read(os.path.join(directory, "konaos.checked.json")))
            for name in ("vfs_router", "vfs_dev", "vfs_fs", "vfs_system", "object"):
                self.assertEqual(plan["objects"][name]["place"], "vfs")
                self.assertTrue(any(owner.startswith(name + ":") and zone == "vfs" and role == "code"
                                    for owner, (_, size, zone, role) in link["areas"].items()
                                    if size), name)


class TestExecStagesItsPathInFixedCore(unittest.TestCase):
    """The provider sees a stable nucleus workspace across CODE changes."""

    def test_exec_prepares_through_the_vfs_gate_before_launch(self):
        policy = read(os.path.join(ROOT, "kernel", "vfs", "nucleus_policy.c"))
        prepare = policy.split("static int prepare_user", 1)[1].split("\n}")[0]
        self.assertLess(prepare.index("vfs_ws_enter(VFS_WS_VIEW_PATH)"),
                        prepare.index("process_prepare("))
        self.assertIn("VFS_WS_NORM_A", prepare)
        self.assertLess(prepare.index("process_prepare("),
                        prepare.index("vfs_ws_leave(VFS_WS_VIEW_PATH)"))
        source = read(os.path.join(ROOT, "kernel", "syscall.c"))
        call = source.split("static void syscall_exec(uint16_t block)", 1)[1].split("\n}")[0]
        self.assertLess(call.index("syscall_exec_prepare("), call.index("process_launch("))

    def test_root_prepare_keeps_own_path_view_until_origin_capture(self):
        source = read(os.path.join(ROOT, "kernel", "process", "process.c"))
        prepare = source.split("int process_exec(", 1)[1].split("/* Phase 2", 1)[0]
        self.assertLess(prepare.index("vfs_ws_enter(VFS_WS_VIEW_PATH)"),
                        prepare.index("VFS_WS_IN_A[length] = path[length]"))
        invoke = prepare.index("kos_vfs_invoke(KOS_VFS_POLICY_PREPARE,")
        self.assertLess(invoke, prepare.index("vfs_ws_leave(VFS_WS_VIEW_PATH)", invoke))
        policy = read(os.path.join(ROOT, "kernel", "vfs", "nucleus_policy.c"))
        root = policy.split("case KOS_VFS_POLICY_PREPARE:", 1)[1].split("case ", 1)[0]
        self.assertIn("vfs_cwd_for(PROCESS_KERNEL_PARENT)", root)
        self.assertIn("vfs_path_normalize_at(root, request->path, VFS_WS_NORM_A,", root)
        self.assertIn("process_prepare(VFS_WS_NORM_A,", root)

    def test_the_retired_scratch_leaves_no_declaration_behind(self):
        for rel in ("kernel/process/process.c",
                    "kernel/include/process.h",
                    "kernel/process/launch.asm"):
            self.assertNotIn("kos_process_path_scratch",
                             read(os.path.join(ROOT, rel)), rel)

    def test_the_checked_workspace_has_fixed_backing(self):
        found = symbols(os.path.join(PROD_SUBDIR, "konaos.map"))
        checked = json.loads(read(os.path.join(PROD_SUBDIR, "konaos.checked.json")))
        workspace = found["_vfs_workspace"]
        self.assertTrue(any(start <= workspace < start + size and zone == "nucleus" and role == "data"
                            for start, size, zone, role in checked["areas"].values()))


class TestNsClient(unittest.TestCase):
    def test_client_checks_the_documented_paths(self):
        text = read(CLIENT)
        for token in ('bind("/system/drivers.man"',
                      'bind("/dev/console", 0u, &type) == -KOS_ENOENT',
                      'bind("/dev/input/keyboard"',
                      'list("/system"',
                      "ns selftest: OK"):
            self.assertIn(token, text, token)
        # A root-level name has no provider owner: the router refuses it
        # instead of falling back to a provider.
        self.assertIn('check("bind-root-name"', text)
        self.assertIn('== -KOS_ENOENT', text)
        # Channel calls go through RST 20h; NS_OP through RST 30h.
        self.assertIn("rst\t0x20", read(os.path.join(ROOT, "tests", "ns", "nscall.asm")))
        self.assertIn("KOS_SYSCALL_NS_OP", text)
        for token in ('check("stale-call"', 'check("rebound-call"', 'check("table-emfile"',
                      'check("full-exclusive-no-acquire"', 'check("exclusive-blocks-exclusive"',
                      'check("exclusive-allows-shared"', 'check("shared-allows-exclusive"',
                      'check("notify-subscribe"', 'check("notify-unbind-unsubscribes"',
                      'check("child-exit-unsubscribes"', 'check("child-parent-notify"',
                      'check("last-call"'):
            self.assertIn(token, text, token)
        self.assertIn("KFILE_OP_READ", text)
        self.assertIn("KFILE_OP_SEEK", text)
        self.assertIn("KFILE_OP_META", text)
        # CWD traversal through provider validation (architecture 4.10),
        # including the root itself.
        for token in ('chdir("/system")', 'chdir("..")',
                      'chdir("/dev/input")',
                      'chdir("/dev/video") == -KOS_ENOTDIR',
                      'chdir("/fs/NOSUCH") == -KOS_ENOENT',
                      'getcwd(', 'check("cwd-after-child"'):
            self.assertIn(token, text, token)
        # A refused chdir leaves the stored CWD untouched.
        self.assertIn('check("cwd-survives-refusal"', text)

    def test_child_program_uses_the_standard_handles(self):
        text = read(CHILD)
        self.assertIn("NS_STARTUP_STDOUT", text)
        self.assertIn("foreign call", text)
        self.assertIn("nschild: OK", text)
        # The child checks the CWD inheritance rule from its own side.
        self.assertIn('chdir("/system")', text)
        self.assertIn("getcwd(cwd", text)

    def test_sdk_variant_exposes_the_family(self):
        header = read(SDK_HEADER)
        for token in ("int bind(const char *path, unsigned int flags,"
                      " unsigned char *type);",
                      "int unbind(unsigned char handle);",
                      "int list(const char *path, unsigned int "
                      "*cookie,"):
            self.assertIn(token, header, token)
        source = read(SDK_SOURCE)
        for token in ("KOS_SYSCALL_BIND", "KOS_SYSCALL_UNBIND",
                      "KOS_SYSCALL_NS_ENUM", "KOS_SYSCALL_CHDIR",
                      "KOS_SYSCALL_GETCWD", "kos_bind_block",
                      "kos_unbind_block", "kos_ns_enum_block",
                      "kos_chdir_block", "kos_getcwd_block"):
            self.assertIn(token, source, token)
        gate = read(SDK_GATE)
        # The five argument blocks the marshalling writes: bind 8, unbind
        # 1, ns_enum 12, chdir 4 and getcwd 4 bytes, in the one writable
        # SDK data area.
        self.assertIn(".area _KOS_SDK_DATA", gate)
        self.assertIn("_kos_bind_block::\n\t.ds\t8", gate)
        self.assertIn("_kos_unbind_block::\n\t.ds\t1", gate)
        self.assertIn("_kos_ns_enum_block::\n\t.ds\t12", gate)
        self.assertIn("_kos_chdir_block::\n\t.ds\t4", gate)
        self.assertIn("_kos_getcwd_block::\n\t.ds\t4", gate)
        self.assertIn("EXE_DEFAULT_CODEBASE", read(RULE_MK))
        self.assertIn("nsgate", read(EXE_MK))


class TestNsImageLayout(unittest.TestCase):
    def setUp(self):
        self.map_path = os.path.join(IMAGE_SUBDIR, "konaos.map")
        if not os.path.exists(self.map_path):
            self.fail("build-ns-selftest missing; run make ns-selftest")
        self.syms = symbols(self.map_path)

    def test_namespace_objects_link_into_vfs_code(self):
        link = json.loads(read(os.path.join(IMAGE_SUBDIR, "konaos.checked.json")))
        for name in ("_vfs_ns_bind", "_vfs_ns_unbind", "_vfs_ns_enum",
                     "_vfs_ns_open", "_vfs_ns_op",
                     "_kos_object_dispatch"):
            address = self.syms[name]
            self.assertTrue(any(start <= address < start + size and zone == "vfs" and role == "code"
                                for start, size, zone, role in link["areas"].values()), name)
        # Local binds can change the DATA6 reference page while VFS is banked.
        start, size, zone, role = link["areas"]["process:_CODE"]
        self.assertEqual((zone, role), ("nucleus", "code"))
        self.assertTrue(start <= self.syms["_vfs_channel_bind"] < start + size)
        # The stage-3 lookup is gone from every image: the
        # family is the production front end and nothing calls it.
        self.assertNotIn("_ipc_lookup", self.syms)

    def test_the_acceptance_image_routes_the_family(self):
        """The cached syscall selector reaches the linked object
        dispatcher for the assigned namespace family."""
        source = read(os.path.join(ROOT, "kernel", "syscall.c"))
        self.assertNotIn("KOS_NS_HANDLES", source)
        self.assertIn("uint8_t selector = kos_syscall_number;", source)
        self.assertIn("kos_vfs_invoke(selector, kos_syscall_args)", source)
        policy = read(os.path.join(ROOT, "kernel", "vfs", "nucleus_policy.c"))
        self.assertIn("kos_object_dispatch(selector, argument)", policy)
        self.assertIn("_kos_object_dispatch", self.syms)
        self.assertIn("_vfs_ns_bind", self.syms)


if __name__ == "__main__":
    unittest.main()
