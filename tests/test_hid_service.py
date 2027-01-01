"""Wire and physical level semantics of the service-capable input peer."""
import struct
import unittest

from tests.z80sim import IocCommandPeer, ioc_crc16


class TestHidService(unittest.TestCase):
    def setUp(self):
        self.peer = IocCommandPeer(level=77)

    def command(self, data, status=0):
        frame = self.peer._handle_request(0x13, 0x39, bytes(data))
        self.assertEqual(frame[:2], b"\xa5\x5a")
        self.assertEqual(int.from_bytes(frame[2:4], "little"), len(frame) - 6)
        self.assertEqual(frame[4:7], bytes([0x93, 0x39, status]))
        self.assertEqual(ioc_crc16(frame[2:-2]), int.from_bytes(frame[-2:], "big"))
        return frame[7:-2]

    def line(self, high):
        self.assertEqual(bool(self.peer.ctrl_read() & 32), high)

    def test_retained_and_rearmed_independent_causes(self):
        p = self.peer
        p.mouse_mount()
        p.mouse_event(dx=12)
        p.mouse_event(dx=-12)
        self.line(False)
        self.assertEqual(self.command([3]), b"\3")
        self.line(True)
        self.assertEqual(self.command([3, 0, 0]), b"\2\0\0")
        self.line(False)
        for b in b"xyz":
            p.hid_put(b)
        self.line(True)
        self.assertEqual(self.command([3, 2, 0]), b"\3\1\0xy")
        self.line(False)
        self.assertEqual(self.command([1, 1, 0]), b"\2\0\0z")
        self.assertEqual(self.command([3, 0, 1]), bytes(3) + b"\3" + bytes(9))
        self.line(False)
        p.mouse_event()
        self.line(False)
        p.mouse_event(wheel=-1)
        self.line(True)

    def test_saturation_edges_and_detach(self):
        p = self.peer
        self.assertEqual(self.command([3, 13, 1]), bytes(13))
        p.mouse_mount()
        p.mouse_event(1, 32767, -32767)
        p.mouse_event(0, 12, -12)
        p.mouse_event(1)
        self.assertEqual(self.command([3, 0, 1]), bytes(3) +
                         struct.pack("<BBBhhhB", 3, 1, 1, 32767, -32767, 0, 1))
        p.mouse_event(1)
        self.line(False)
        p.mouse_mount(False)
        self.line(True)
        p.mouse_mount()
        self.assertEqual(self.command([3, 0, 1]), bytes(3) + b"\1" + bytes(8) + b"\1")
        p.mouse_event(2)
        self.command([3, 0, 1])
        p.mouse_event()
        self.line(True)
        self.assertEqual(self.command([3, 0, 1])[-1], 2)

    def test_bad_requests_preserve_data_and_mask(self):
        p = self.peer
        p.mouse_mount()
        p.mouse_event(1)
        p.hid_put(42)
        for data in ([], [4], [3, 0], [1, 17, 0], [0, 14, 1], [1, 0, 2], [3] * 4):
            self.assertEqual(self.command(data, 1), b"")
            self.assertEqual((p.notify_mask, p.hid_pending()), (1, 3))
        self.assertEqual(self.command([3, 13, 1]), bytes(3) +
                         b"\3\1\1" + bytes(7) + b"*")
        self.line(False)

    def test_reset_during_rearm(self):
        p = self.peer
        p.service_faults.append("reset")
        self.assertEqual(self.command([3, 0, 0]), bytes(3))
        self.assertEqual(p.notify_mask, 1)
        p.mouse_mount()
        p.mouse_event(dx=1)
        self.line(False)
        p.hid_put(0)
        self.line(True)
        self.assertEqual(self.command([3, 0, 0]), b"\3\1\0")
        self.line(False)
        self.assertEqual(self.command([3, 13, 1])[-1], 0)
        self.assertEqual(p.notify_mask, 3)
