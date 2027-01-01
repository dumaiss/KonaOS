"""Public whole-page publication in the isolated process image (make process_test)."""
from collections import Counter
from pathlib import Path
import re

from tests import test_processes as t
from tests.test_processes import (le16, kphys, hardware, ARGS, PAGE, FREE, OPEN, CLOSE,
                                  PREPARE, EINVAL, ENOSPC, EBUSY, EXEC, EXIT, UNITS)

NAMED = 0x25  # KOS_SYSCALL_XMEM_NAME
PUBLISH, ACQUIRE, WITHDRAW = 1, 2, 3
ENOENT, EEXIST = 5, 16
RUNTIME, SHARED = 1, 3  # KOS_XMEM_TYPE_*


class TestPublication(t.ViewCase):
    def named(self, z, op, source=0, name=b'key', error=0):
        self.put(z, 0x600, name + b'\0')
        block = bytes([op, 0]) + le16(0x600) + le16(source)
        if error:
            return self.fails(z, NAMED, block, error)
        return self.ok(z, NAMED, block)

    def test_last_pid_has_a_distinct_page_tag_and_acquisition(self):
        z = self.zoned()
        # Reserve prior rows with the same policy fixture used for the
        # all-identity queue proof. Only two programs need live backing.
        harness = t.TestProcessOwnership()
        harness.syms = self.syms
        harness.enter_gate(z)
        for slot in range(1, 31):
            self.assertEqual(harness.invoke(z, "_process_slot_alloc"), slot)
        harness.leave_gate(z)
        self.exec_child(z)
        self.assertEqual(self.running(z), 31)
        source = self.source(z)
        page = self.page(z, source)
        self.assertEqual(self.owners(z)[page-128], 32)
        self.named(z, PUBLISH, source)
        alias = self.named(z, ACQUIRE)
        self.assertEqual(self.owners(z)[page-128], 64)
        self.assertEqual(self.counts(z), bytes(31) + b"\1")
        self.named(z, WITHDRAW, source)
        self.free(z, alias)
        self.assertEqual(self.owners(z)[page-128], 32)
        self.free(z, source)
        self.exit(z, 0)
        self.assertEqual(self.counts(z), bytes(32))

    def test_initialized_page(self):
        z = self.zoned()
        old = self.owners(z)
        source = self.alloc(z, PAGE)
        self.write(z, source, 0, 0x8000, t.pattern(23, PAGE))
        self.named(z, PUBLISH, source)
        alias = self.named(z, ACQUIRE, name=b'KEY')
        self.assertEqual(self.read(z, alias, 0, 0x8000, PAGE), t.pattern(23, PAGE))
        self.named(z, WITHDRAW, source)
        self.ok(z, FREE, le16(alias))
        self.ok(z, FREE, le16(source))
        self.assertEqual(self.owners(z), old)
        self.vacant(z)

    def row(self, z, handle):
        at = self.object_base(z, self.running(z)) + 26 * (handle >> 4)
        return bytes(z.phys[at:at + 26])

    def registry(self, z):
        return self.kbytes(z, '_shm_names', 16 * 14)

    def vacant(self, z):
        rows = bytearray(self.registry(z))
        self.assertTrue(rows[9])
        rows[9::14] = bytes(16)  # only generation history survives
        self.assertEqual(rows, bytes(224))
        self.assertEqual(self.kbytes(z, '_shm_links', 512), bytes(512))

    def counts(self, z, slot=0):
        return bytes(self.field(z, pid, 83+slot, 1)[0] for pid in range(32))

    def page(self, z, handle):
        return self.row(z, handle)[8]

    def snapshot(self, z):
        return (self.object_snapshot(z), self.registry(z),
                self.owners(z), self.kbytes(z, '_kos_page_free', 1), self.pool(z),
                tuple(self.field(z, pid, 37, 8) for pid in range(32)), bytes(z.phys[self.view_base(z, 0):self.view_base(z, 0)+8192]),
                tuple((self.image(z, pid), self.field(z, pid, 83, 16)) for pid in range(32)), hardware(z), t.mirror(z),
                tuple(bytes(z.phys[p * PAGE:(p + 1) * PAGE])
                      for p in set(self.registry(z)[8::14]) if p >= 128))

    def unchanged(self, z, action):
        before = self.snapshot(z)
        action()
        self.assertEqual(self.snapshot(z), before)

    def source(self, z, seed=23):
        h = self.alloc(z, PAGE)
        self.write(z, h, 0, 0x8000, t.pattern(seed, PAGE))
        return h

    def free(self, z, h):
        self.ok(z, FREE, le16(h))

    def manager(self, z, op, pid, records=b''):
        """Manufacture a kernel request in the fixed process image. No scheduler."""
        request = bytearray(29)
        request[:2] = bytes([op, pid])
        request[10:12] = le16(0x600)
        request[23:25] = le16(0x700)
        self.put(z, 0x600, records)
        self.call(z, NAMED, request, stops=('_kos_xmem_dispatch',))
        self.assertEqual(z.mapper.dat_bank, 0)
        self.assertEqual(z.mapper.physical(z.pc), 0x88 * PAGE + z.pc)
        ret = z.rd16(z.sp)
        z.pc = self.sym('_kos_xmem_system_manage')
        self.assertEqual(z.mapper.physical(z.pc), 0x88 * PAGE + z.pc)
        z.h, z.l = divmod(ARGS, 256)
        reason, _ = z.run(t.LIMIT, stops=t.StopSet([ret]), check_first=False)
        self.assertEqual((reason, z.mapper.dat_bank, z.mapper.physical(z.pc)),
                         ("stop", 0, kphys(ret)))
        rc = z.de
        self.run_to(z, ('p_return',))
        return rc

    def takeover(self, z, h, control, allowed):
        records = b''.join(le16(control) + bytes([i, 0]) for i in range(7)) + le16(h) + bytes(2)
        rc = self.manager(z, 10, self.running(z), records)
        self.assertEqual(rc, 0 if allowed else 65536 - EINVAL)
        if allowed:
            self.assertEqual(self.get(z, 0x700, 8), self.row(z, control)[8:15] + self.row(z, h)[8:9])

    def test_takeover_and_republication(self):
        z = self.zoned()
        control = self.alloc(z, 7, UNITS)
        s = self.source(z)
        self.takeover(z, s, control, True)
        self.named(z, PUBLISH, s)
        self.unchanged(z, lambda: self.takeover(z, s, control, False))
        a = self.named(z, ACQUIRE)
        self.unchanged(z, lambda: self.takeover(z, a, control, False))
        self.named(z, WITHDRAW, s)
        self.unchanged(z, lambda: self.takeover(z, s, control, False))
        self.unchanged(z, lambda: self.named(z, PUBLISH, s, b'other', EBUSY))
        self.free(z, a)
        self.takeover(z, s, control, True)
        self.named(z, PUBLISH, s, b'other')
        a = self.named(z, ACQUIRE, name=b'other')
        self.free(z, s)
        self.unchanged(z, lambda: self.takeover(z, a, control, False))
        self.free(z, a)
        self.free(z, control)

    def test_bad_key_type_pid_and_generation(self):
        z = self.zoned()
        s = self.source(z)
        for key in (b'', b'ab cd', b'/', b'\xfe', b'123456789', b'123456789A'):
            self.unchanged(z, lambda: self.named(z, PUBLISH, s, key, EINVAL))
        for h in (0, 0xffff, 0x201, s | 8, self.alloc(z, 1), self.alloc(z, PAGE-1),
                  self.alloc(z, PAGE+1), self.alloc(z, 1, UNITS), self.alloc(z, 2, UNITS)):
            self.unchanged(z, lambda: self.named(z, PUBLISH, h, error=EINVAL))
        self.named(z, PUBLISH, s, b'a_B.1234')
        self.unchanged(z, lambda: self.named(z, PUBLISH, s, b'A_b.1234', EEXIST))
        self.unchanged(z, lambda: self.named(z, PUBLISH, s, b'x', EBUSY))
        other = self.source(z, 5)
        self.unchanged(z, lambda: self.named(z, WITHDRAW, other, b'a_B.1234', EINVAL))
        a = self.named(z, ACQUIRE, name=b'A_B.1234')
        self.unchanged(z, lambda: self.named(z, PUBLISH, a, b'x', EINVAL))
        self.exec_child(z)
        self.unchanged(z, lambda: self.named(z, PUBLISH, s, b'x', EINVAL))
        self.unchanged(z, lambda: self.fails(z, FREE, le16(a), EINVAL))
        self.exit(z, 0)
        self.free(z, a)
        self.named(z, WITHDRAW, s, b'a_B.1234')
        self.named(z, ACQUIRE, name=b'A_B.1234', error=ENOENT)

    def refuses(self, z, op, reserved, name, source, error, at=ARGS):
        """One raw request with its block at `at`, refused without a change."""
        self.put(z, at, (bytes([op, reserved]) + le16(name) + le16(source))[:0x2000 - at])
        before = self.snapshot(z)
        self.set_regs(z, 1)
        z.a, z.h, z.l, z.pc = NAMED, at >> 8, at & 255, self.sym('p_call')
        z.iff1 = z.iff2 = True
        self.run_to(z, ('p_return',))
        self.assertEqual((z.f & 1, z.a, z.h << 8 | z.l), (1, error, 0))
        self.assertEqual(self.snapshot(z), before)

    def test_request_block_and_borrowed_string_edges(self):
        z = self.zoned()
        s = self.source(z)
        z.sp = 0xD800  # Keep the process stack clear of the strings below E000h.
        self.put(z, 0x600, b'NAME\0')
        for op, reserved, source in ((0, 0, s), (4, 0, s), (255, 0, s), (PUBLISH, 1, s),
                                     (ACQUIRE, 0x80, 0), (WITHDRAW, 8, s), (ACQUIRE, 0, s)):
            with self.subTest(op=op, reserved=reserved, source=source):
                self.refuses(z, op, reserved, 0x600, source, EINVAL)
        for name in (0, 0xFF, 0xE000, 0xFFFF):
            with self.subTest(name=name):
                self.refuses(z, PUBLISH, 0, name, s, EINVAL)
        for at in (0xFE, 0x1FFB, 0x1FFF, 0x2000):
            with self.subTest(block=at):
                kept = self.get(z, at, 6)
                self.refuses(z, PUBLISH, 0, 0x600, s, EINVAL, at)
                self.put(z, at, kept)
        # No terminator below E000h, with one to nine characters in reach.
        for length in (1, 8, 9):
            self.put(z, 0xE000 - length, b'ABCDEFGHI'[:length])
            self.refuses(z, PUBLISH, 0, 0xE000 - length, s, EINVAL)
        # The last block and the last eight-character string that fit.
        self.put(z, 0xDFF7, b'abcdefgh\0')
        self.put(z, 0x1FFA, bytes([PUBLISH, 0]) + le16(0xDFF7) + le16(s))
        z.a, z.h, z.l, z.pc = NAMED, 0x1F, 0xFA, self.sym('p_call')
        self.run_to(z, ('p_return',))
        self.assertEqual((z.f & 1, z.h << 8 | z.l), (0, 0))
        self.assertEqual(self.registry(z)[:8], b'ABCDEFGH')
        self.refuses(z, PUBLISH, 0, 0xDFF7, s, EEXIST)
        self.refuses(z, WITHDRAW, 1, 0xDFF7, s, EINVAL)
        self.named(z, WITHDRAW, s, b'ABCDEFGH')
        # One character at the end of the window. A string across two pages.
        # Bytes after the terminator are no part of the name.
        for at, text, key in ((0xDFFE, b'z\0', b'Z'), (0x1FFE, b'cross\0', b'CROSS'),
                              (0x600, b'A\0B', b'A')):
            kept = self.get(z, at, len(text))
            self.put(z, at, text)
            self.ok(z, NAMED, bytes([PUBLISH, 0]) + le16(at) + le16(s))
            self.put(z, at, kept)
            self.assertEqual(self.registry(z)[:8], key.ljust(8, b'\0'))
            self.free(z, self.named(z, ACQUIRE, name=key))
            self.named(z, WITHDRAW, s, key)
        self.vacant(z)

    def test_name_read_through_an_open_view(self):
        z = self.zoned()
        s, text = self.source(z), self.alloc(z, PAGE)
        self.put(z, 0x2010, b'HOME\0')
        self.write(z, text, 0x10, 0x8000, b'viewed\0')
        v, at, _ = self.prepare(z, text, 0, 1, PAGE)
        self.assertEqual(at, 0x2000)
        self.shows(z, OPEN, v, (9,))
        self.ok(z, NAMED, bytes([PUBLISH, 0]) + le16(at + 0x10) + le16(s))
        self.assertEqual(self.registry(z)[:8], b'VIEWED\0\0')
        self.shows(z, CLOSE, v, (9,))
        self.ok(z, NAMED, bytes([PUBLISH, 0]) + le16(at + 0x10) + le16(text))
        self.assertEqual(self.registry(z)[14:22], b'HOME\0\0\0\0')

    def test_info_types(self):
        z = self.zoned()
        s = self.source(z)
        def info(h):
            self.ok(z, t.INFO, le16(h) + le16(0x700))
            return self.get(z, 0x700, 8)
        private = le16(PAGE) * 2 + bytes([0, 0, RUNTIME, 0])
        self.assertEqual(info(s), private)
        self.named(z, PUBLISH, s)
        a = self.named(z, ACQUIRE)
        self.assertEqual((info(s), info(a)), (private, le16(PAGE) * 2 + bytes([0, 0, SHARED, 0])))
        self.free(z, a)
        self.named(z, WITHDRAW, s)
        self.assertEqual(info(s), private)

    def native(self, z, address, page, write=None):
        # A single LD on the selected working page. No vector or copy entry
        # can fit between this instruction and the checked successor.
        at = 0x780
        code = bytes([0x32 if write is not None else 0x3a]) + le16(address)
        self.put(z, at, code)
        if write is not None:
            z.a = write
        z.pc = at
        # Stopping the clock leaves a latched tick. Deliver it after the LD.
        z.rt_hz = 0
        tick, z.nmi_pending = z.nmi_pending, False
        self.assertEqual(z.mapper.physical(at), self.image(z, self.running(z))[0] * PAGE + at)
        self.assertEqual(z.mapper.physical(address), page * PAGE + (address & (PAGE - 1)))
        before = (hardware(z), z.sp, z.iff1, z.iff2)
        start = z.tstates
        z.step()
        self.assertEqual((z.pc, z.tstates - start), (at + 3, 13))
        self.assertEqual((hardware(z), z.sp, z.iff1, z.iff2), before)
        z.rt_hz = 40000
        z.nmi_pending = tick
        return z.a

    def test_local_views_foreign_saved_mapping_nested_exit_and_fault(self):
        z = self.zoned()
        z.rt_hz = 40000
        old = self.owners(z)
        s = self.source(z)
        page = self.page(z, s)
        source_view, base, _ = self.prepare(z, s, 0, 1, PAGE)
        self.shows(z, OPEN, source_view, (9,))
        self.named(z, PUBLISH, s)
        a = self.named(z, ACQUIRE)
        parent_view, parent_addr, _ = self.prepare(z, a, 0, 2, PAGE)
        self.shows(z, OPEN, parent_view, (11,))
        self.assertEqual((base, parent_addr), (0x2000, 0x6000))
        self.unchanged(z, lambda: self.fails(z, FREE, le16(s), EBUSY))
        parent = hardware(z)
        parent_alias = a
        parent_views = (self.record(z, source_view), self.record(z, parent_view))
        for fault in (False, True):
            self.exec_child(z)
            self.plan(z, 1, (0x40 | 8 | 4, 0, 0, 0))
            a = self.named(z, ACQUIRE)
            self.assertEqual(self.named(z, ACQUIRE), a)
            v, addr, length = self.prepare(z, a, 0, 1, PAGE)
            self.assertEqual((addr, length), (0x8000, PAGE))
            self.shows(z, OPEN, v, (12,))
            self.assertEqual(self.view(z, addr), page * PAGE)
            self.native(z, addr + 49, page, 0x57)
            self.put(z, 0x500, b'live')
            self.copy(z, 0x500, addr + 19, 4)
            self.free(z, a)
            self.unchanged(z, lambda: self.fails(z, FREE, le16(a), EBUSY))
            self.exec_child(z)
            self.named(z, ACQUIRE)
            self.named(z, ACQUIRE)
            self.exit(z, 0)
            self.assertEqual(self.counts(z)[:3], bytes([1, 1, 0]))
            self.assertEqual(self.view(z, addr), page * PAGE)
            if fault:
                z.pc = self.sym('p_ret')
                self.run_to(z, ('p_return',))
                self.assertEqual(z.hl, t.EFAULT)
            else:
                self.shows(z, CLOSE, v, (12,))
                self.free(z, a)
                self.refused(z, OPEN, v, EINVAL)
                self.fails(z, FREE, le16(a), EINVAL)
                self.named(z, ACQUIRE)
                self.exit(z, 0)
            self.assertEqual(hardware(z), parent)
            self.assertEqual((self.record(z, source_view), self.record(z, parent_view)), parent_views)
            self.assertEqual(self.get(z, parent_addr + 19, 4), b'live')
            self.assertEqual(self.native(z, parent_addr + 49, page), 0x57)
            self.assertEqual(self.counts(z)[:3], bytes([1, 0, 0]))
        self.shows(z, CLOSE, parent_view, (11,))
        self.free(z, parent_alias)
        self.shows(z, CLOSE, source_view, (9,))
        self.free(z, s)
        self.assertEqual(self.owners(z), old)

    def test_publisher_first_and_generation_wrap(self):
        z = self.zoned()
        s = self.source(z)
        page = self.page(z, s)
        self.named(z, PUBLISH, s)
        self.named(z, ACQUIRE)
        self.exec_child(z)
        a = self.named(z, ACQUIRE)
        self.assertEqual(self.manager(z, 7, 0), 0)
        self.assertEqual(self.counts(z)[:2], bytes([0, 1]))
        self.assertEqual(self.registry(z)[10:12], bytes(2))
        self.assertEqual(self.owners(z)[page - 128], 64)
        self.named(z, ACQUIRE, error=ENOENT)
        for i in range(15):
            replacement = self.source(z, 198)
            self.assertEqual(replacement >> 4, 1)  # slot 0 is the surviving local acquisition
            self.named(z, PUBLISH, replacement)
            new = self.named(z, ACQUIRE)
            self.assertNotEqual(new, a)
            self.assertNotEqual(self.page(z, new), page)
            self.assertEqual(self.read(z, a, 0, 0x8000, 32), t.pattern(23, 32))
            self.free(z, new)
            self.free(z, replacement)
        before = self.free_pages(z)
        self.free(z, a)
        self.assertEqual(self.free_pages(z), before + 2)  # payload and last table page
        self.assertEqual(self.owners(z)[page - 128], 0)
        self.unchanged(z, lambda: self.fails(z, FREE, le16(a), EINVAL))

    def test_zero_total_refuses_orphaned_counts_and_links(self):
        z = self.zoned()
        source = self.source(z)
        self.named(z, PUBLISH, source)
        # Both halves of another process's acquisition must be absent,
        # including the last slot of the last process page.
        def refuse(action):
            for at in (self.slot(z, 31) + 83, kphys(self.sym('_shm_links')) + 31 * 16):
                self.assertEqual(z.phys[at], 0)
                z.phys[at] = 1
                self.unchanged(z, action)
                z.phys[at] = 0
        refuse(lambda: self.named(z, WITHDRAW, source, error=EINVAL))
        refuse(lambda: self.fails(z, FREE, le16(source), EINVAL))
        acquired = self.named(z, ACQUIRE)
        self.named(z, WITHDRAW, source)
        refuse(lambda: self.fails(z, FREE, le16(acquired), EINVAL))
        self.free(z, source)
        refuse(lambda: self.fails(z, FREE, le16(acquired), EINVAL))
        self.free(z, acquired)
        self.vacant(z)

    def test_epoch_does_not_publish_a_segment(self):
        z = self.zoned()
        source = self.source(z)
        self.named(z, PUBLISH, source)
        acquired = self.named(z, ACQUIRE)
        self.assertEqual([self.row(z, h)[24] for h in (source, acquired)], [1, 1])
        sentinel = b'S' * t.SEG_INFO_SIZE
        self.put(z, 0x700, sentinel)
        self.fails(z, t.SEG_INFO, bytes([1, 0]) + le16(0x700), EINVAL)
        self.assertEqual(self.get(z, 0x700, len(sentinel)), sentinel)
        self.free(z, source)
        self.fails(z, t.SEG_INFO, bytes([1, 0]) + le16(0x700), EINVAL)
        self.free(z, acquired)

    def test_checked_custody_refusals(self):
        z = self.zoned()
        s = self.source(z)
        page = self.page(z, s)
        owner = kphys(self.sym('_kos_page_owner')) + page - 128
        rows = self.object_base(z, 0)
        slot = kphys(self.sym('_shm_names'))

        def corrupt(at, action, value=None):
            old = z.phys[at]
            z.phys[at] = old ^ 1 if value is None else value
            self.unchanged(z, action)
            z.phys[at] = old

        before = self.free_pages(z)
        corrupt(self.slot(z, 31) + 83, lambda: self.named(z, PUBLISH, s, error=EINVAL))
        corrupt(owner, lambda: self.named(z, PUBLISH, s, error=EINVAL))
        self.named(z, PUBLISH, s)
        corrupt(owner, lambda: self.named(z, WITHDRAW, s, error=EINVAL))
        corrupt(owner, lambda: self.named(z, ACQUIRE, error=EINVAL))
        corrupt(owner, lambda: self.fails(z, FREE, le16(s), EINVAL))
        self.named(z, WITHDRAW, s)
        self.assertEqual(z.phys[owner], 1)
        self.named(z, PUBLISH, s)
        a = self.named(z, ACQUIRE)
        self.prepare(z, a, 0, 1, PAGE)
        self.prepare(z, s, 0, 1, PAGE)
        x, y = rows + 26 * (s >> 4), rows + 26 * (a >> 4)
        for at in (slot + 8, slot + 9, slot + 10, slot + 11, slot + 12, x, x + 1, x + 2, x + 3, x + 4, x + 5,
                   x + 7, x + 8, x + 24, x + 25, y, y + 1, y + 2, y + 3, y + 4, y + 5,
                   y + 7, y + 8, kphys(self.sym("_shm_links")), y + 24, y + 25, owner):
            with self.subTest(at=at):
                corrupt(at, lambda: self.named(z, WITHDRAW, s, error=EINVAL))
        corrupt(y + 1, lambda: self.fails(z, FREE, le16(a), EINVAL), 1)
        corrupt(x + 25, lambda: self.fails(z, FREE, le16(s), EINVAL), 0)
        corrupt(x, lambda: self.fails(z, FREE, le16(s), EINVAL), 1)
        corrupt(owner, lambda: self.fails(z, FREE, le16(a), EINVAL))
        self.named(z, WITHDRAW, s)
        corrupt(owner, lambda: self.fails(z, FREE, le16(a), EINVAL))
        self.free(z, a)
        self.assertEqual(z.phys[owner], 1)
        self.named(z, PUBLISH, s)
        a = self.named(z, ACQUIRE)
        # A nonfinal release also checks custody before its count store.
        self.assertEqual(self.named(z, ACQUIRE), a)
        corrupt(owner, lambda: self.fails(z, FREE, le16(a), EINVAL))
        links = (x + 8, rows + 26 * (a >> 4) + 8, slot + 8)
        for at in links:  # Consistent links to a page outside SRAM.
            z.phys[at] = 127
        self.unchanged(z, lambda: self.fails(z, FREE, le16(a), EINVAL))
        for at in links:
            z.phys[at] = page
        self.assertEqual(self.counts(z)[0], 2)
        self.free(z, a)
        self.assertEqual(self.counts(z)[0], 1)
        self.free(z, s)
        self.prepare(z, a, 0, 1, PAGE)
        corrupt(owner, lambda: self.fails(z, FREE, le16(a), EINVAL))
        self.free(z, a)
        self.assertEqual((z.phys[owner], self.free_pages(z)), (0, before + 2))

    def test_slots_rows_counts_views_and_last_compact_link(self):
        z = self.zoned()
        old = self.owners(z)
        handles = [self.source(z) for _ in range(17)]
        for i, s in enumerate(handles[:16]):
            self.named(z, PUBLISH, s, bytes([65 + i]))
        a = self.named(z, ACQUIRE, name=b'A')
        self.named(z, WITHDRAW, handles[0], b'A')
        self.unchanged(z, lambda: self.named(z, PUBLISH, handles[16], b'Q', ENOSPC))
        self.unchanged(z, lambda: self.named(z, PUBLISH, handles[16], b'B', EEXIST))
        self.named(z, ACQUIRE, name=b'Q', error=ENOENT)
        self.free(z, a)
        self.named(z, PUBLISH, handles[16], b'Q')
        for h in handles:
            self.free(z, h)
        self.assertEqual(self.owners(z), old)

        s = self.source(z)
        fillers = [self.alloc(z, 1) for _ in range(31)]
        # Publication needs no local alias. Failure to acquire one is atomic.
        self.named(z, PUBLISH, s)
        self.unchanged(z, lambda: self.named(z, ACQUIRE, error=ENOSPC))
        self.free(z, fillers.pop())
        for _ in range(5):
            self.free(z, self.alloc(z, 1))
        a = self.named(z, ACQUIRE)
        self.assertEqual(self.kbytes(z, "_shm_links", 1), b"\xff")
        self.assertEqual(a, 0x1f7)
        for _ in range(254):
            self.assertEqual(self.named(z, ACQUIRE), a)
        self.unchanged(z, lambda: self.named(z, ACQUIRE, error=ENOSPC))
        self.assertEqual(self.counts(z)[0], 255)
        for _ in range(16):
            self.prepare(z, a, 0, 1, 1)
        self.unchanged(z, lambda: self.fails(z, PREPARE, self.prepare_block(a, 0, 1, 1), ENOSPC))
        for _ in range(255):
            self.free(z, a)
        self.assertFalse(self.live(z, 0))
        self.named(z, WITHDRAW, s)
        for h in fillers + [s]:
            self.free(z, h)
        self.assertEqual(self.owners(z), old)

    def test_transfer_extents_and_obscured_pin(self):
        z = self.zoned()
        s = self.source(z)
        self.named(z, PUBLISH, s)
        a = self.named(z, ACQUIRE)
        for op in (t.READ, t.WRITE):
            self.ok(z, op, le16(a) + le16(PAGE) + le16(0xffff) + bytes(4))
            for start, n in ((PAGE, 1), (PAGE+1, 0), (PAGE-1, 2), (0xffff, 2), (0x10000, 0),
                             (0x40100, 1), (0xffffff, 1)):
                block = le16(a) + le16(start & 65535) + le16(0x600) + le16(n) + bytes([start >> 16, 0])
                self.unchanged(z, lambda: self.fails(z, op, block, EINVAL))
        self.write(z, a, PAGE-1, 0x600, b'Z')
        self.assertEqual(self.read(z, s, PAGE-1, 0x600, 1), b'Z')
        self.fails(z, PREPARE, self.prepare_block(a, 65536, 1, 1), EINVAL)
        v, _, n = self.prepare(z, a, PAGE - 1, 1, 2)
        self.assertEqual(n, 1)
        other, _, _ = self.prepare(z, s, 0, 1, 1)
        self.shows(z, OPEN, v, (9,))
        self.shows(z, OPEN, other, (9,))
        self.unchanged(z, lambda: self.fails(z, FREE, le16(a), EBUSY))
        self.shows(z, CLOSE, other, (9,))
        self.shows(z, CLOSE, v, (9,))
        self.free(z, a)
        self.refused(z, OPEN, v, EINVAL)

    def test_failed_launch_and_handler(self):
        z = self.zoned()
        self.exec_child(z)
        s = self.source(z)
        self.named(z, PUBLISH, s)
        a = self.named(z, ACQUIRE)
        at = kphys(self.sym('_process_test_cwd_fail'))
        z.phys[at] = 1
        state = (self.registry(z), self.row(z, a), self.row(z, s))
        self.fails(z, EXEC, le16(0x0600) + le16(1) + bytes(4), ENOSPC)
        z.phys[at] = 0
        self.assertEqual(state, (self.registry(z), self.row(z, a), self.row(z, s)))
        self.arm_event(z, 1)
        self.take_irq(z)
        self.run_to(z, ('p_event',))
        for op, h in ((PUBLISH, s), (ACQUIRE, 0), (WITHDRAW, s)):
            self.unchanged(z, lambda: self.named(z, op, h, error=EBUSY))
        self.event_return(z, ('p_idle',))
        self.exit(z, 0)
        self.vacant(z)

    def contained(self, z):
        """The fixture's panic entry is reached with child slot 1 still reserved."""
        self.assertEqual((z.pc, z.mapper.physical(z.pc)),
                         (self.sym('_panic'), kphys(self.sym('_panic'))))
        self.assertNotEqual(self.states(z)[1], 0)
        self.assertEqual(z.mapper.dat_bank, 0)
        message = b'process could not release mapped state\0'
        self.assertEqual(bytes(z.rd(z.hl + i) for i in range(len(message))), message)

    def test_closed_view_invalidated_before_backing_return(self):
        for kind in ('private', 'source', 'orphan'):
            with self.subTest(kind=kind):
                z = self.zoned()
                h = self.source(z)
                if kind != 'private':
                    self.named(z, PUBLISH, h)
                    if kind == 'orphan':
                        acquired = self.named(z, ACQUIRE)
                        self.free(z, h)
                        h = acquired
                view, _, _ = self.prepare(z, h, 0, 1, PAGE)
                at = self.view_base(z) + 12 * (view >> 3)
                self.assertEqual(z.phys[at] & 7, view & 7)
                before = self.owners(z)
                stop = '_kos_pages_free' if kind == 'private' else '_kos_pages_exchange'
                self.call(z, FREE, le16(h), stops=(stop,))
                self.assertEqual(self.owners(z), before)
                self.assertEqual(z.phys[at] & 7, 0)
                self.run_to(z, ('p_return',))
                self.assertFalse(z.f & 1)
                self.refused(z, OPEN, view, EINVAL)

    def test_reclaim_requires_reciprocal_table_occupancy(self):
        for kind in ('private', 'source', 'orphan', 'exit'):
            with self.subTest(kind=kind):
                z = self.zoned()
                parent = self.source(z)
                self.exec_child(z)
                h = self.source(z)
                if kind != 'private':
                    self.named(z, PUBLISH, h)
                    if kind in ('orphan', 'exit'):
                        acquired = self.named(z, ACQUIRE)
                        if kind == 'orphan':
                            self.free(z, h)
                            h = acquired
                self.plan(z, 1)
                view, _, _ = self.prepare(z, h, 0, 1, PAGE)
                if kind == 'exit':
                    self.shows(z, OPEN, view, (9,))
                    # Include an activation in the retirement census.
                    at = self.view_base(z) + 192
                    z.phys[at:at+3] = bytes([1, view, 0])
                page, slot = self.field(z, 0, 253, 2)
                self.assertEqual(self.field(z, 1, 253, 1)[0], page)
                reverse = kphys(self.sym('_private_objects')) + 1 + slot
                self.assertEqual(z.phys[reverse], 1)
                z.phys[reverse] = 0
                payload = self.page(z, h) * PAGE
                initial = bytes(z.phys[payload:payload+PAGE])
                if kind == 'exit':
                    def manager_state():
                        at = self.view_base(z, 1)
                        return (self.registry(z), self.object_snapshot(z), self.owners(z),
                                bytes(z.phys[at:at+256]), self.field(z, 1, 37, 8),
                                self.field(z, 1, 83, 16))
                    held = manager_state()
                    self.call(z, EXIT, bytes(2),
                              stops=('_panic', '_kos_pages_release', 'p_return', 'p_idle'))
                    self.contained(z)
                    self.assertEqual(held, manager_state())
                    self.assertEqual(initial, bytes(z.phys[payload:payload+PAGE]))
                    continue
                self.unchanged(z, lambda: self.fails(z, FREE, le16(h), EINVAL))
                self.assertEqual(initial, bytes(z.phys[payload:payload+PAGE]))
                z.phys[reverse] = 1
                self.free(z, h)
                self.exit(z, 0)
                self.assertEqual(self.read(z, parent, 0, 0x8000, PAGE), t.pattern(23, PAGE))
                self.free(z, parent)
                self.assertEqual(self.owners(z)[page-128], 0)

    def test_exit_stops_on_damaged_links(self):
        slot = kphys(self.sym('_shm_names'))
        for damage in ('alias', 'source', 'backlink', 'vacated'):
            with self.subTest(damage=damage):
                z = self.zoned()
                self.exec_child(z)
                s = self.source(z)
                self.named(z, PUBLISH, s)
                self.named(z, ACQUIRE)
                rows = self.object_base(z, 1)
                if damage == 'vacated':
                    # The slot looks free while its source row is still bound.
                    z.phys[slot + 8] = z.phys[slot + 10] = 0
                else:
                    z.phys[{'alias': kphys(self.sym('_shm_links')) + 16, 'source': slot + 11,
                            'backlink': rows + 26 * (s >> 4) + 25}[damage]] ^= 1
                held = (self.registry(z), self.object_snapshot(z), self.owners(z))
                self.call(z, EXIT, bytes(2),
                          stops=('_panic', '_kos_pages_release', 'p_return', 'p_idle'))
                self.contained(z)
                self.assertEqual(held, (self.registry(z), self.object_snapshot(z),
                                        self.owners(z)))

    def test_open_view_survives_publisher_loss(self):
        z = self.zoned()
        s = self.source(z)
        page = self.page(z, s)
        self.named(z, PUBLISH, s)
        self.exec_child(z)
        self.plan(z, 1, (0x40 | 8 | 4, 0, 0, 0))
        a = self.named(z, ACQUIRE)
        v, addr, _ = self.prepare(z, a, 0, 1, PAGE)
        self.shows(z, OPEN, v, (12,))
        mapped = hardware(z)
        self.assertEqual(self.manager(z, 7, 0), 0)
        self.assertEqual((hardware(z), self.view(z, addr)), (mapped, page * PAGE))
        self.assertEqual(self.get(z, addr, 64), t.pattern(23, 64))
        self.assertEqual(self.owners(z)[page - 128], 64)
        self.unchanged(z, lambda: self.fails(z, FREE, le16(a), EBUSY))
        self.shows(z, CLOSE, v, (12,))
        before = self.free_pages(z)
        self.free(z, a)
        self.assertEqual(self.free_pages(z), before + 2)
        self.vacant(z)
        self.refused(z, OPEN, v, EINVAL)

    def test_every_slot_is_searched(self):
        z = self.zoned()
        slot = kphys(self.sym('_shm_names'))
        keys = [b'PREFIX_' + bytes([65 + i]) for i in range(14)] + [b'PREFIX_', b'P']
        sources = [self.source(z) for _ in keys]
        for i, (s, key) in enumerate(zip(sources, keys)):
            self.named(z, PUBLISH, s, key)
            self.assertEqual(self.registry(z)[14 * i:14 * i + 8], key.ljust(8, b'\0'))
        for i, (s, key) in enumerate(zip(sources, keys)):
            a = self.named(z, ACQUIRE, name=key)
            self.assertEqual(self.page(z, a), self.page(z, s))
            self.assertEqual(self.field(z, 0, 83, 16), bytes(j == i for j in range(16)))
            self.unchanged(z, lambda: self.named(z, PUBLISH, s, key, EEXIST))
            self.free(z, a)
        for key in (b'PREFIX_Z', b'PREFIX', b'Q'):
            self.unchanged(z, lambda: self.named(z, ACQUIRE, name=key, error=ENOENT))
        for i in (5, 2):
            self.named(z, WITHDRAW, sources[i], keys[i])
        # Slot 2 is the first vacancy. Residue there refuses any search that
        # passes it, while a match in an earlier slot is still found.
        for at in (0, 10, 11, 12):
            z.phys[slot + 28 + at] = 1
            for op, s, key in ((PUBLISH, sources[2], b'NEW'), (ACQUIRE, 0, b'P'), (ACQUIRE, 0, b'Q')):
                self.unchanged(z, lambda: self.named(z, op, s, key, EINVAL))
            self.free(z, self.named(z, ACQUIRE, name=keys[1]))
            z.phys[slot + 28 + at] = 0
        self.named(z, PUBLISH, sources[5], keys[5])
        self.named(z, PUBLISH, sources[2], keys[2])
        self.assertEqual((self.registry(z)[28:36], self.registry(z)[70:78]), (keys[5], keys[2]))
        for s in sources:
            self.free(z, s)
        self.vacant(z)

    def test_terminal_failure_before_sweep_and_reuse(self):
        for rollback in (False, True):
            for orphan in (False, True):
                with self.subTest(rollback=rollback, orphan=orphan):
                    z = self.zoned()
                    if not rollback and not orphan:
                        self.exec_child(z)
                    s = self.source(z)
                    self.named(z, PUBLISH, s)
                    if orphan:
                        self.named(z, ACQUIRE)
                        self.free(z, s)
                    if not rollback and orphan:
                        self.exec_child(z)
                    page = self.registry(z)[8]
                    # An unrelated orphan damaged to the departing PID's tag
                    # would be swept by an unchecked cleanup path.
                    z.phys[kphys(self.sym('_kos_page_owner')) + page - 128] = 2
                    held = (self.registry(z), self.object_snapshot(z))
                    stops = ('_panic', '_kos_pages_release', 'p_return', 'p_idle')
                    if rollback:
                        z.phys[kphys(self.sym('_process_test_cwd_fail'))] = 1
                        self.call(z, EXEC, le16(0x0600) + le16(1) + bytes(4),
                                  stops=('_process_slot_release',) + stops)
                        self.assertEqual(z.pc, self.sym('_process_slot_release'))
                        self.run_to(z, stops)
                    else:
                        self.call(z, EXIT, bytes(2), stops=stops)
                    self.contained(z)
                    self.assertEqual(self.owners(z)[page - 128], 2)
                    self.assertEqual(held, (self.registry(z), self.object_snapshot(z)))

    def test_alias_row_reused_as_private(self):
        z = self.zoned()
        self.exec_child(z)
        old = self.owners(z)
        s = self.source(z)
        self.named(z, PUBLISH, s)
        a = self.named(z, ACQUIRE)
        self.named(z, WITHDRAW, s)
        self.free(z, a)
        for i in range(2):
            h = self.alloc(z, 1)
            self.assertEqual((h >> 4, self.row(z, h)[25]), (a >> 4, 0))
            if not i:
                self.free(z, h)
        self.exit(z, 0)
        self.assertEqual(self.free_pages(z), old.count(0) + 7)

    def test_interrupt_alignment_public_and_refusals(self):
        """Port P1's instruction-boundary NMI/IRQ alignment probe to the public
        XMEM_NAME route, including shm_key and refusal paths."""
        lst = Path('build-process-test/kernel_syscall_xmem.lst').read_text()

        def addr(name):
            m = re.search(r'^\s*([0-9A-F]{8})\s+\d+\s+_' + name + r'::?', lst, re.M)
            self.assertIsNotNone(m, name)
            return int(m.group(1), 16)

        base = self.sym('_kos_shm_named') - addr('kos_shm_named')
        regions = {
            name: (base + addr(name), base + addr(end))
            for name, end in (
                ('shm_source', 'shm_local'),
                ('shm_local', 'shm_drained'),
                ('shm_drained', 'local_views_drop'),
                ('local_views_drop', 'shm_change'),
                ('shm_change', 'shm_key'),
                ('shm_key', 'kos_shm_named'),
                ('kos_shm_named', 'kos_xmem_free'),
                ('kos_xmem_free', 'xmem_transfer'),
            )
        }
        regions['exchange'] = (self.sym('_kos_pages_exchange'), self.sym('_kos_pages_free'))

        orig_run_to = self.run_to

        def run_aligned(z, names, limit=t.LIMIT, mode=None, seen=None, masked=None, hits=None):
            if not mode:
                return orig_run_to(z, names, limit)
            stops = {self.sym(n) for n in names}
            for step in range(limit):
                at = z.pc
                if step and at in stops:
                    return at
                if z.mapper.dat_bank == 0 and at not in seen:
                    for name, (lo, hi) in regions.items():
                        if lo <= at < hi:
                            bank = 0x80 if name == 'exchange' else 0x88
                            if bank == 0x88 and z.mapper.entries[3] != 0x8b:
                                continue  # policy pair at the same logical address
                            self.assertEqual(z.mapper.physical(at), bank * PAGE + at)
                            if mode == 'irq' and not (z.iff1 and not z.ei_delay and z.im == 2):
                                masked.add(at)
                                break
                            seen.add(at)
                            hits[name] += 1
                            sp = z.sp

                            def state():
                                return (hardware(z), t.mirror(z), z.iff1, z.iff2,
                                        z.a, z.f, z.bc, z.de, z.hl, z.ix, z.iy)

                            before = state()
                            if mode == 'nmi':
                                z.nmi_pending = True
                            else:
                                z.assert_int(t.CTC3_VECTOR)
                            z.step()
                            self.assertNotEqual(z.pc, at)
                            self.assertEqual(z.sp, sp - 2)
                            self.assertEqual(z.mapper.translate(z.sp)[0], 'sram')
                            if mode == 'nmi':
                                self.assertEqual(z.pc, 0x66)
                            for _ in range(4000):
                                z.step()
                                if z.pc == at and z.sp == sp:
                                    break
                            else:
                                self.fail(('interrupt did not return', mode, name, hex(at), hex(z.pc)))
                            self.assertEqual(before, state(), (mode, name, hex(at)))
                            break
                z.step()
            self.fail(('no stop', names, hex(z.pc)))

        for mode in ('nmi', 'irq'):
            with self.subTest(mode=mode):
                z = self.zoned()
                old = self.owners(z)
                s = self.source(z)
                other = self.source(z, 5)
                seen, masked, hits = set(), set(), Counter()
                self.run_to = lambda z_, names_, limit=t.LIMIT: run_aligned(
                    z_, names_, limit, mode=mode, seen=seen, masked=masked, hits=hits)
                try:
                    # Refusal paths through shm_key and kos_shm_named:
                    self.named(z, PUBLISH, s, b'', EINVAL)
                    self.named(z, PUBLISH, s, b'123456789', EINVAL)
                    self.named(z, PUBLISH, s, b'bad/key', EINVAL)
                    self.named(z, ACQUIRE, name=b'MISSING', error=ENOENT)
                    # Normal publish/acquire/view/busy/withdraw/release + refusals:
                    self.named(z, PUBLISH, s)
                    self.named(z, PUBLISH, other, b'KEY', EEXIST)
                    self.named(z, PUBLISH, s, b'second', EBUSY)
                    self.named(z, WITHDRAW, other, b'KEY', EINVAL)
                    a = self.named(z, ACQUIRE)
                    self.assertEqual(self.named(z, ACQUIRE), a)
                    v, _, _ = self.prepare(z, a, 0, 1, PAGE)
                    self.shows(z, OPEN, v, (9,))
                    self.free(z, a)
                    self.fails(z, FREE, le16(a), EBUSY)
                    self.shows(z, CLOSE, v, (9,))
                    self.named(z, WITHDRAW, s)
                    self.free(z, a)
                    self.named(z, PUBLISH, s)
                    a = self.named(z, ACQUIRE)
                    self.free(z, s)
                    self.free(z, a)
                    self.free(z, other)
                finally:
                    self.run_to = orig_run_to
                self.assertEqual(self.owners(z), old)
                self.vacant(z)
                if mode == 'nmi':
                    self.assertEqual(set(hits), set(regions))
                    self.assertGreater(hits['shm_key'], 0)
                else:
                    self.assertTrue(seen or masked)


class TestSegmentReuse(t.LoaderCase):
    named = TestPublication.named
    manager = TestPublication.manager
    row = TestPublication.row
    takeover = TestPublication.takeover

    def test_segment_survives_equal_publication_epoch(self):
        z = self.boot()
        self.load(z, 'zones.exe')
        before = self.seg_info(z, 1)
        source = self.alloc(z, PAGE)
        self.named(z, PUBLISH, source)
        acquired = self.named(z, ACQUIRE)
        self.assertEqual(self.row(z, acquired)[24], 1)
        self.assertEqual(self.seg_info(z, 1), before)
        self.exit(z, 0)

    def test_nonzero_zone_segment_reused_as_runtime(self):
        z = self.boot()
        self.load(z, 'zones.exe')
        segments = [self.seg_info(z, i) for i in range(1, 6)]
        h = next(s['handle'] for s in segments if s['zone'])
        self.assertNotEqual(self.row(z, h)[25], 0)
        self.named(z, PUBLISH, h, error=EINVAL)
        self.takeover(z, h, self.alloc(z, 7, UNITS), True)
        self.exit(z, 0)
        self.install(z, b"")
        self.exec_child(z)
        self.assertEqual(self.running(z), 1)
        for _ in range((h >> 4) + 1):
            private = self.alloc(z, PAGE)
            self.assertEqual(self.row(z, private)[25], 0)
        self.assertEqual(private >> 4, h >> 4)
        self.ok(z, FREE, le16(private))


def setUpModule():
    """Fail, rather than skip, when the image is absent, differs from its own
    link output or lacks the mapped entry points. Source age is not checked:
    run make process_test first."""
    from pathlib import Path
    from ihx import parse_ihx
    image = Path(t.IMAGE)
    syms = t.z80sim.read_symbols(t.MAP)
    rom = image.read_bytes()
    linked = parse_ihx(image.with_suffix('.ihx').read_text(), top=len(rom))
    if len(rom) != 524288 or any(rom[at] != b for at, b in linked.items()):
        raise AssertionError('process_test.bin differs from the linked process fixture')
    for name in ('_kos_shm_named', '_kos_xmem_system_manage', '_kos_xmem_dispatch',
                 '_kos_pages_exchange', '_shm_names'):
        if name not in syms:
            raise AssertionError('missing process fixture symbol ' + name)
