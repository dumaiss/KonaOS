"""Resource capacity and shared read-ahead integration coverage."""
import itertools
import struct
import unittest
from pathlib import Path
import tests.test_iocfat as rings
import test_production_shell as shell

class TestSharedFour(rings.TestHandleRings):

    def inspect_rings(self):
        def read(addr, n):
            at = self.driver_physical(self.z, addr, "driver_state")
            return bytes(self.z.phys[at:at + n])
        first = self.syms['_iocfat_ring_first']
        state_base = first & 0xE000
        owners = read(first + 24, 2)
        self.assertEqual(len([v for v in owners if v != 255]), len(set((v for v in owners if v != 255))))
        addresses = []
        for at, owner in [(first, owners[1]), (first + 12, owners[0])]:
            rec = read(at, 12)
            pos = int.from_bytes(rec[:4], 'little')
            addr = int.from_bytes(rec[4:6], 'little')
            addresses.append(addr)
            self.assertGreaterEqual(addr, state_base)
            self.assertLessEqual(addr + 1024, state_base + 8192)
            if owner == 255:
                self.assertEqual(rec[11], 0)
            self.assertIn(owner, (*range(8), 255))
            self.assertLessEqual(rec[10], 2)
            if rec[11] & 128:
                self.assertEqual(rec[11], 128 | owner)
                for block in range(rec[10]):
                    n = int.from_bytes(rec[6 + block * 2:8 + block * 2], 'little')
                    self.assertEqual(read(addr + block * 512, n), getattr(self, 'contents', {}).get(owner, self.want)[pos + block * 512:pos + block * 512 + n])
        self.assertEqual(abs(addresses[0] - addresses[1]), 1024)
        return owners

    def step_read(self, handle, offset):
        super().step_read(handle, offset)
        self.inspect_rings()

    def test_all_24_selection_orders_and_independent_cursors(self):
        hs = [self.open_ro('/fs/S.EXE') for _ in range(4)]
        rest = [self.open_ro('/fs/S.EXE') for _ in range(4)]
        path = '/fs/S.EXE'
        self.put(self.z, 7552, path.encode() + b'\x00')
        self.put(self.z, 7424, struct.pack('<HHHBB', 7552, len(path), shell.KFS_O_READ, 0, 0))
        _, carry, _ = self.syscall(self.z, shell.SYS_BIND, 7424)
        self.assertEqual(carry, 1)
        self.assertEqual(self.z.a, 23)
        self.assertEqual(len([s for s in self.z.hid.fs2_slots if s]), 8)
        for i, h in enumerate(rest, 4):
            self.step_read(h, i * 512)
        for h in rest:
            self.close(h)
        for order in itertools.permutations(range(4)):
            for i in order:
                self.step_read(hs[i], i * 4096)
            for i in reversed(order):
                before = self.mapping()
                status, carry = self.raw_call(hs[i], shell.KFILE_OP_READ, 8192, 256, shell.DESC_OUT)
                self.assertEqual((status, carry), (256, 0))
                self.assert_user_return(before)
                self.assertEqual(self.bytes_at(8192, 256), self.want[i * 4096 + 256:i * 4096 + 512])
        for h in hs:
            self.close(h)

    def test_four_distinct_large_contents(self):
        self.contents = {i: bytes(((j * 13 + i * 47) % 256 for j in range(20004))) for i in range(4)}
        for i, data in self.contents.items():
            self.z.hid.fs2_add('U%d.BIN' % i, data)
        hs = [self.open_ro('/fs/U%d.BIN' % i) for i in range(4)]
        for off in range(0, 2048, 173):
            for i, h in enumerate(hs):
                pos = i * 4096 + off
                self.assertEqual(self.read(h, pos, 8192, 173)[0], 173)
                self.assertEqual(self.bytes_at(8192, 173), self.contents[i][pos:pos + 173])
                self.inspect_rings()
        for h in hs:
            self.close(h)

    def test_close_reuse_with_three_survivors(self):
        hs = [self.open_ro('/fs/S.EXE') for _ in range(4)]
        for i, h in enumerate(hs):
            self.step_read(h, i * 4096)
        for i in range(4):
            self.close(hs[i])
            hs[i] = self.open_ro('/fs/S.EXE')
            self.step_read(hs[i], (3 - i) * 4096)
            for j, h in enumerate(hs):
                self.step_read(h, j * 4096 + 512)
        for h in hs:
            self.close(h)

    def test_cached_duplicate_close_reuse_and_path_staging(self):
        for n in range(10):
            self.z.hid.fs2_add('F%d.BIN' % n, bytes([n]) * 3000)
        a = self.open_ro('/fs/F0.BIN')
        b = self.open_ro('/fs/F0.BIN')
        for h, pos in [(a, 0), (b, 1024)]:
            self.assertEqual(self.read(h, pos, 8192, 256)[0], 256)
            self.assertEqual(self.bytes_at(8192, 256), bytes(256))
        self.close(a)
        for n in range(1, 10):
            c = self.open_ro('/fs/F%d.BIN' % n)
            self.assertEqual(self.read(c, 0, 8192, 256)[0], 256)
            self.assertEqual(self.bytes_at(8192, 256), bytes([n]) * 256)
            self.close(c)
            self.assertEqual(self.read(b, 1024, 8192, 256)[0], 256)
            self.assertEqual(self.bytes_at(8192, 256), bytes(256))
        self.close(b)

    def test_copy_refusal_after_owner_reassignment_keeps_cursor(self):
        hs = [self.open_ro('/fs/S.EXE') for _ in range(4)]
        for i, h in enumerate(hs):
            self.step_read(h, i * 4096)
        self.seek(hs[0], 1024)

        def refuse(z):
            entry = self.checked_link["drivers"]["iocfat"]["endpoints"][0]["dispatch"]
            self.assertTrue(self.driver_here(z, entry, "driver_file"))
            self.assertEqual(z.b, shell.KFILE_OP_READ)
            # Wait until the provider has selected the new ring owner and
            # is about to copy. Substitute an index with no live request.
            copy = self.syms["ipc_copy"]
            self.step(lambda m: m.pc == copy and m.mapper.physical(copy) == self.nucleus(copy))
            z.ix ^= 0x2000
        self.actions = [refuse]
        before = self.mapping()
        self.assertEqual(self.raw_call(hs[0], shell.KFILE_OP_READ, 8192, 256, shell.DESC_OUT), (-2, 0))
        self.assertFalse(self.actions)
        self.assert_user_return(before)
        self.inspect_rings()
        self.assertEqual(self.raw_call(hs[0], shell.KFILE_OP_READ, 8192, 256, shell.DESC_OUT), (256, 0))
        self.assertEqual(self.bytes_at(8192, 256), self.want[1024:1280])
        self.assert_user_return(before)
        for h in hs:
            self.close(h)

    def test_path_comparison_and_directory_staging_with_two_residents(self):
        hs = [self.open_ro('/fs/S.EXE') for _ in range(3)]
        self.z.hid.fs2_add('C.BIN', b'cacheable' * 300)
        c = self.open_ro('/fs/C.BIN')
        self.close(c)
        for order in [(0, 1), (1, 0)]:
            for i in order:
                self.step_read(hs[i], i * 4096)
            c = self.open_ro('/fs/C.BIN')
            self.close(c)
            for i in order:
                self.step_read(hs[i], i * 4096 + 256)
            self.put(self.z, 7552, b'/fs\x00')
            self.put(self.z, 7424, struct.pack('<HHHHHH', 7552, 3, 0, 8192, 280, 0))
            before = self.mapping()
            _, carry, _ = self.syscall(self.z, 9, 7424)
            self.assertEqual(carry, 0)
            count = self.z.rd(7434) | self.z.rd(7435) << 8
            self.assertGreater(count, 0)
            self.assert_user_return(before)
            for i in order:
                self.step_read(hs[i], i * 4096 + 512)
        for h in hs:
            self.close(h)

    def test_three_retained_plus_loader_and_cleanup(self):
        from pathlib import Path
        self.close(self.joy)
        self.close(self.sound)
        child = (Path(shell.ROOT) / 'build-validation/sys/modules/fs_child.exe').read_bytes()
        self.z.hid.fs2_add('CHILD.EXE', child)
        self.z.hid.fs2_add('BAD.EXE', b'bad executable')
        hs = [self.open_ro('/fs/S.EXE') for _ in range(3)]

        def execute(path):
            self.put(self.z, 7552, path.encode() + b'\x00')
            self.put(self.z, 7520, b'tail-42\x00')
            self.put(self.z, 7424, struct.pack('<HHHHBHH', 7552, len(path), 7520, 7, 8, 0, 0))
            z = self.z
            physical = z.mapper.physical(self.CODE + 1)
            self.put(z, self.CODE, b'\xf7\x00')
            z.halted = False
            z.iff1 = z.iff2 = False
            z.pc, z.a, z.hl = (self.CODE, 5, 7424)
            before = z.tstates
            self.step(lambda m: m.pc == self.CODE + 1 and m.mapper.physical(m.pc) == physical)
            if not z.f & 1:
                z.wr(7424 + 5, 0)  # WAIT for the returned five-byte identity.
                z.pc, z.a, z.hl = (self.CODE, 0x16, 7424)
                self.step(lambda m: m.pc == self.CODE + 1 and m.mapper.physical(m.pc) == physical)
            return (z.hl, z.f & 1, z.tstates - before)
        for i, h in enumerate(hs):
            self.step_read(h, i * 4096)
        peer = self.z.hid
        original_read = peer._fs2_read
        def refuse_loader_read(seq, data):
            return peer._fs2_reply(peer.CMD_FS2_READ, seq, peer.ST_FS2_IO)
        peer._fs2_read = refuse_loader_read
        _, carry, _ = execute('/fs/CHILD.EXE')
        self.assertEqual(carry, 1)
        self.assertEqual(sum(slot is not None for slot in peer.fs2_slots), 3)
        peer._fs2_read = original_read
        status, carry, _ = execute('/fs/CHILD.EXE')
        self.assertEqual((status, carry), (42, 0))
        self.assertEqual(sum((x is not None for x in self.z.hid.fs2_slots)), 3)
        _, carry, _ = execute('/fs/BAD.EXE')
        self.assertEqual(carry, 1)
        self.assertEqual(sum((x is not None for x in self.z.hid.fs2_slots)), 3)
        # Fill every slot: as many as this process has rows for, the others
        # in the controller, as if another client held them.
        rows = sum(row[1] == 255 for row in self.bound_rows())
        rest = [self.open_ro('/fs/S.EXE') for _ in range(min(5, rows))]
        for i, slot in enumerate(peer.fs2_slots):
            if slot is None:
                peer.fs2_slots[i] = 'other client'
        _, carry, _ = execute('/fs/CHILD.EXE')
        self.assertEqual(carry, 1)
        self.assertEqual(sum((x is not None for x in self.z.hid.fs2_slots)), 8)
        for h in rest:
            self.close(h)
        peer.fs2_slots = [None if slot == 'other client' else slot for slot in peer.fs2_slots]
        after = self.mapping()
        self.assertEqual(after[0][8:], self.before[0][8:])
        self.assertEqual(after[1], self.before[1])
        self.assertEqual(bytes(after[0]), after[2])
        self.before = after
        for i, h in enumerate(hs):
            self.step_read(h, i * 4096 + 256)
            self.close(h)

    def bound_rows(self):
        """Read the shell's channel slice from the allocated process page."""
        return [self.process_bytes(self.z, 0, 156 + 4*i, 4) for i in range(16)]

    def bind_result(self, path):
        self.put(self.z, 0x1d80, path.encode() + b'\0')
        self.put(self.z, 0x1d00, struct.pack('<HHHBB', 0x1d80, len(path), shell.KFS_O_READ, 0, 0))
        return self.syscall(self.z, shell.SYS_BIND, 0x1d00)

    def test_global_24_rows_mixed_providers_exhaustion_reuse_and_failed_bind(self):
        # ROMFS bindings let this reach VFS exhaustion independently of the FS2 slots.
        original = [row for row in self.bound_rows() if row[1] != 255]
        self.assertEqual([(row[1], row[2], row[3]) for row in original],
                         [(0, 5, 0), (0, 3, 0), (0, 5, 1), (0, 0x85, 2),
                          (0, 1, 0), (0, 8, 0), (0, 7, 0)])
        card = [self.open_ro('/fs/S.EXE') for _ in range(3)]
        rom = [self.open_ro('/system/shell.exe') for _ in range(16 - len(original) - len(card))]
        rows = self.bound_rows()
        self.assertEqual(sum(row[1] != 255 for row in rows), 16)
        _, carry, _ = self.bind_result('/system/shell.exe')
        self.assertEqual((carry, self.z.a), (1, 23))
        # A failed local allocation must close the newly acquired fourth controller token.
        _, carry, _ = self.bind_result('/fs/S.EXE')
        self.assertEqual((carry, self.z.a), (1, 23))
        self.assertEqual(sum(slot is not None for slot in self.z.hid.fs2_slots), 3)
        for index, handle in enumerate(card):
            self.step_read(handle, index * 4096)
            before = self.mapping()
            self.assertEqual(self.raw_call(handle, shell.KFILE_OP_READ, 0x2000, 128, shell.DESC_OUT), (128, 0))
            self.assertEqual(self.bytes_at(0x2000, 128), self.want[index * 4096 + 256:index * 4096 + 384])
            self.assert_user_return(before)
        self.close(rom[-1])
        replacement = self.open_ro('/system/shell.exe')
        self.assertEqual(replacement & 31, rom[-1] & 31)
        self.assertNotEqual(replacement, rom[-1])
        rom[-1] = replacement
        # Rewind each remaining ROMFS handle and check read length and mapping restoration.
        for handle in rom:
            self.seek(handle, 0)
            self.assertEqual(self.raw_call(handle, shell.KFILE_OP_READ, 0x2000, 16, shell.DESC_OUT), (16, 0))
            current = self.mapping()
            self.assertEqual(current[0][8:], self.before[0][8:])
            self.assertEqual(current[1], self.before[1])
            self.assertEqual(bytes(current[0]), current[2])
            self.before = current
        for handle in card + rom:
            self.close(handle)
        self.assertEqual([row for row in self.bound_rows() if row[1] != 255], original)

    def test_suspended_parent_retains_many_romfs_rows_through_fourth_slot_loader(self):
        retained = [self.open_ro('/system/shell.exe') for _ in range(5)]
        self.test_three_retained_plus_loader_and_cleanup()
        for handle in retained:
            self.seek(handle, 0)
            self.assertEqual(self.raw_call(handle, shell.KFILE_OP_READ, 0x2000, 16, shell.DESC_OUT), (16, 0))
            current = self.mapping()
            self.assertEqual(current[0][8:], self.before[0][8:])
            self.assertEqual(current[1], self.before[1])
            self.assertEqual(bytes(current[0]), current[2])
            self.before = current
            self.close(handle)

    def test_media_generation_and_all_slot_reopen_turnover(self):
        for _ in range(3):
            handles = [self.open_ro('/fs/S.EXE') for _ in range(8)]
            for i, handle in enumerate(handles):
                self.step_read(handle, i * 512)
            self.z.hid.fs2_bump_generation()
            for handle in handles:
                self.assertEqual(self.read(handle, 0, 0x2000, 16)[0], -21)
                self.close(handle)
            self.assertEqual(self.z.hid.fs2_slots, [None] * 8)


    def _check_truncate_with_third_slot(self, close_third):
        self.contents = {
            index: bytes((offset * 11 + index * 37 + (offset >> 8)) & 255
                         for offset in range(20001 + index))
            for index in range(4)
        }
        for index, data in self.contents.items():
            self.z.hid.fs2_add('T%d.BIN' % index, data)
        writer = self.bind(self.z, '/fs/T0.BIN', shell.KFS_O_READ | 0x02)
        readers = [self.open_ro('/fs/T%d.BIN' % index) for index in range(1, 4)]
        self.assertNotEqual(len(self.contents[2]) & 255, 0)
        for index, handle in enumerate(readers, 1):
            offset = index * 4096
            self.assertEqual(self.read(handle, offset, 0x2000, 173)[0], 173)
            self.assertEqual(self.bytes_at(0x2000, 173), self.contents[index][offset:offset + 173])
            self.inspect_rings()
        if close_third:
            self.close(readers[1])
        before = self.mapping()
        self.assertEqual(self.raw_call(writer, self.KFILE_OP_TRUNCATE,
                                      de=513), (0, 0))
        self.assert_user_return(before)
        self.assertEqual(len(self.z.hid.fs2_files[('T0.BIN',)]), 513)
        self.assertEqual(self.raw_call(writer, 3, self.BUFFER, 16, shell.DESC_OUT), (0, 0))  # KFILE_OP_META
        # Public kfs_stat.size is four bytes into the output record.
        self.assertEqual(int.from_bytes(self.bytes_at(self.BUFFER + 4, 4), 'little'), 513)
        for index, handle in enumerate(readers, 1):
            if close_third and index == 2:
                continue
            self.assertEqual(self.raw_call(handle, shell.KFILE_OP_READ, 0x2000, 128, shell.DESC_OUT), (128, 0))
            offset = index * 4096 + 173
            self.assertEqual(self.bytes_at(0x2000, 128), self.contents[index][offset:offset + 128])
            self.assert_user_return(before)
        self.assertEqual(self.read(writer, 0, 0x2000, 1024)[0], 513)
        self.assertEqual(self.bytes_at(0x2000, 513), self.contents[0][:513])
        self.inspect_rings()
        self.close(writer)
        for index, handle in enumerate(readers, 1):
            if not (close_third and index == 2):
                self.close(handle)

    def test_truncate_with_four_files_preserves_other_cursors(self):
        self._check_truncate_with_third_slot(False)

    def test_truncate_after_third_close_ignores_retained_slot_size(self):
        self._check_truncate_with_third_slot(True)

    def test_truncate_read_only_guard_and_controller_refusal(self):
        data = bytes((offset * 17 + 3) & 255 for offset in range(1025))
        self.z.hid.fs2_add('WRITE.BIN', data)
        writer = self.bind(self.z, '/fs/WRITE.BIN', shell.KFS_O_READ | 0x02)
        # Eight FILE21 + DIR7 + generation4 + mounted1 place read_only at180.
        physical = self.driver_physical(self.z, self.syms['_iocfat'] + 180, "driver_state")
        self.assertEqual(self.z.phys[physical], 0)
        before = self.z.hid.fs2_counts[self.z.hid.CMD_FS2_TRUNCATE]
        mapping = self.mapping()
        self.z.phys[physical] = 1
        try:
            self.assertEqual(self.raw_call(writer, self.KFILE_OP_TRUNCATE,
                                          de=257), (-20, 0))
        finally:
            self.z.phys[physical] = 0
        self.assertEqual(self.z.hid.fs2_counts[self.z.hid.CMD_FS2_TRUNCATE], before)
        self.assertEqual(bytes(self.z.hid.fs2_files[('WRITE.BIN',)]), data)
        peer = self.z.hid
        original = peer._fs2_truncate
        peer._fs2_truncate = lambda seq, payload: peer._fs2_reply(
            peer.CMD_FS2_TRUNCATE, seq, peer.ST_FS2_READ_ONLY)
        try:
            self.assertEqual(self.raw_call(writer, self.KFILE_OP_TRUNCATE,
                                          de=257), (-20, 0))
        finally:
            peer._fs2_truncate = original
        self.assertEqual(peer.fs2_counts[peer.CMD_FS2_TRUNCATE], before + 1)
        self.assertEqual(bytes(peer.fs2_files[('WRITE.BIN',)]), data)
        self.assertEqual(self.raw_call(writer, 3, self.BUFFER, 16, shell.DESC_OUT), (0, 0))
        self.assertEqual(int.from_bytes(self.bytes_at(self.BUFFER + 4, 4), 'little'), len(data))
        self.assert_user_return(mapping)
        reader = self.open_ro('/fs/WRITE.BIN')
        self.assertEqual(self.raw_call(reader, self.KFILE_OP_TRUNCATE,
                                      de=257), (-20, 0))
        self.close(reader)
        self.close(writer)


class TestCapacityAdmission(shell.ProductionShellCase):
    slots = 8
    fault = None

    def make_cpu(self, card=False, files=None):
        z = super().make_cpu(card, files)
        z.hid.fs2_file_slots = self.slots
        z.hid.fs2_slots = [None] * self.slots
        z.hid.fs2_cookies = [1] * self.slots
        z.hid.fs2_caps_fault = self.fault
        return z

    def test_two_slot_provider_recovers_to_system(self):
        self.slots = 2
        z = self.make_cpu(True)
        self.run_to(z, shell.NO_CARD_PROMPT)
        self.assertIn(shell.NO_FILESYSTEM, self.trace(z))
        self.assertIn('shell.exe', self.type_line(z, 'ls /system', shell.NO_CARD_PROMPT))

    def test_bad_version_recovers_to_system(self):
        self.fault = 'version'
        z = self.make_cpu(True)
        self.run_to(z, shell.NO_CARD_PROMPT)
        self.assertIn(shell.NO_FILESYSTEM, self.trace(z))

    def test_short_caps_recovers_to_system(self):
        self.fault = 'short'
        z = self.make_cpu(True)
        self.run_to(z, shell.NO_CARD_PROMPT)
        self.assertIn(shell.NO_FILESYSTEM, self.trace(z))

    def test_no_directory_recovers_to_system(self):
        self.fault = 'no_dirs'
        z = self.make_cpu(True)
        self.run_to(z, shell.NO_CARD_PROMPT)
        self.assertIn(shell.NO_FILESYSTEM, self.trace(z))

    def test_higher_capacity_admits(self):
        self.slots = 9
        z = self.start(True)
        self.assertNotIn(shell.NO_FILESYSTEM, self.trace(z))


class TestFourSlotIoc(rings.TestHandleRings):
    """An IOC up to level 77 has four slots: /fs works, the fifth open fails."""

    def make_cpu(self, card=False, files=None):
        z = super().make_cpu(card, files)
        z.hid.fs2_file_slots = 4
        z.hid.fs2_slots = [None] * 4
        z.hid.fs2_cookies = [1] * 4
        return z

    def test_fifth_open_is_emfile_and_costs_nothing(self):
        hs = [self.open_ro('/fs/S.EXE') for _ in range(4)]
        path = b'/fs/S.EXE'
        for _ in range(9):      # a leaked provider slot would show by now
            self.put(self.z, 0x1d80, path + b'\0')
            self.put(self.z, 0x1d00, struct.pack('<HHHBB', 0x1d80, len(path), shell.KFS_O_READ, 0, 0))
            _, carry, _ = self.syscall(self.z, shell.SYS_BIND, 0x1d00)
            self.assertEqual((carry, self.z.a), (1, 23))
        self.close(hs.pop())
        hs.append(self.open_ro('/fs/S.EXE'))
        for i, h in enumerate(hs):
            self.step_read(h, i * 4096)
            self.close(h)


class TestFaultFour(rings.TestHandleRings):

    def make_cpu(self, card=False, files=None):
        z = super().make_cpu(card, files)
        z.hid.fs2_read_run = True
        return z

    def test_read_run_error_then_retry_and_generation_drop(self):
        hs = [self.open_ro('/fs/S.EXE') for _ in range(4)]
        for i, h in enumerate(hs):
            self.step_read(h, i * 4096)
        self.z.hid.fs2_run_fault = ('io', 2)
        self.assertEqual(self.read(hs[3], 512, 8192, 768)[0], -10)
        self.z.hid.fs2_run_fault = None
        self.assertEqual(self.read(hs[3], 512, 8192, 768)[0], 768)
        self.assertEqual(self.bytes_at(8192, 768), self.want[512:1280])
        self.z.hid.fs2_bump_generation()
        for h in hs:
            self.assertEqual(self.read(h, 0, 8192, 256)[0], -21)
            self.close(h)
        self.assertEqual(self.z.hid.fs2_slots, [None] * 8)

    def test_fallback_second_block_failure_keeps_completed_bytes(self):
        hs = [self.open_ro('/fs/S.EXE') for _ in range(4)]
        peer = self.z.hid
        peer.fs2_add('PART.BIN', self.want[:6000])
        self.close(hs[3])
        h = self.open_ro('/fs/PART.BIN')
        original = peer._fs2_read

        def fault(seq, data):
            if int.from_bytes(bytes(data[2:6]), 'little') == 1024:
                return peer._fs2_reply(peer.CMD_FS2_READ, seq, peer.ST_FS2_IO)
            return original(seq, data)
        peer._fs2_read = fault
        self.assertEqual(self.read(h, 512, 8192, 768)[0], 512)
        self.assertEqual(self.bytes_at(8192, 512), self.want[512:1024])
        peer._fs2_read = original
        self.assertEqual(self.read(h, 1024, 8192, 256)[0], 256)
        self.assertEqual(self.bytes_at(8192, 256), self.want[1024:1280])
        for f in hs[:3] + [h]:
            self.close(f)
if __name__ == '__main__':
    unittest.main()
