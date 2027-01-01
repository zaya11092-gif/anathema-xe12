#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the offline test device over an anonymous pair of local sockets."""
from contextlib import redirect_stdout
import io
import socket
import struct
from types import SimpleNamespace
import unittest

from usb_fixture import DEVICE, ECM, VENDOR, Fixture, descriptor, readn


class Replay(unittest.TestCase):
    def setUp(self):
        self.device, self.peer = socket.socketpair()
        for sock in (self.device, self.peer):
            sock.settimeout(1)
            self.addCleanup(sock.close)
        self.fixture = Fixture(self.device)
        self.seq = 2**40 + 1

    def hello(self, caps=0x73):
        self.peer.sendall(struct.pack('<III64sI', 0, 68, 0, b'unit test', caps))

    def send(self, kind, body=b''):
        self.peer.sendall(struct.pack('<IIQ', kind, len(body), self.seq) + body)

    def process(self):
        self.peer.shutdown(socket.SHUT_WR)
        self.run_fixture()
        self.check_hello()

    def run_fixture(self):
        with redirect_stdout(io.StringIO()), self.assertRaises(EOFError):
            self.fixture.run()

    def check_hello(self):
        self.assertEqual(struct.unpack('<III', readn(self.peer, 12)), (0, 68, 0))
        self.assertEqual(struct.unpack_from('<I', readn(self.peer, 68), 64), (0x73,))
        self.metadata(0)
        self.assertEqual(self.packet(1), bytes.fromhex('02000000da0b53810031'))

    def packet(self, expected, seq=0):
        kind, size, actual = struct.unpack('<IIQ', readn(self.peer, 16))
        self.assertEqual((kind, actual), (expected, seq))
        return readn(self.peer, size)

    def metadata(self, config, alt=0):
        eps = self.packet(5)
        self.assertEqual(len(eps), 288)
        self.assertEqual(eps[160:], bytes(128))  # no streams
        sizes = struct.unpack_from('<32H', eps, 96)
        self.assertEqual(sizes[19], (0, 2, 16)[config])
        bulk = config == 1 or (config == 2 and alt == 1)
        for ep in (2, 17):
            self.assertEqual(eps[ep], 2 if bulk else 255)
            self.assertEqual(eps[64 + ep], config - 1 if bulk else 255)
            self.assertEqual(sizes[ep], 512 if bulk else 0)
        interfaces = self.packet(4)
        self.assertEqual(len(interfaces), 132)
        self.assertEqual(struct.unpack_from('<I', interfaces), (config,))
        if config == 2:
            self.assertEqual(interfaces[36:38], bytes([2, 10]))

    def test_switch_and_reset(self):
        self.hello()
        self.send(6, b'\x01')
        self.send(6, b'\x02')
        self.send(9, b'\x01\x01')
        self.send(3)
        self.send(7)
        self.process()
        for value in (1, 2):
            self.metadata(value)
            self.assertEqual(self.packet(8, self.seq), bytes([0, value]))
        self.metadata(2, 1)
        self.assertEqual(self.packet(11, self.seq), b'\x00\x01\x01')
        self.assertEqual(self.packet(8, self.seq), bytes(2))
        self.assertEqual(self.fixture.alt, 0)

    def test_get_interface_tracks_each_configured_interface(self):
        ctrl = self.fixture.ctrl

        def query():
            for index in (0, 1, 2):
                self.send(100, ctrl.pack(128, 10, 0x81, 0, 0, index, 1))

        def check(*settings):
            for index in (0, 1, 2):
                packet = self.packet(100, self.seq)
                with self.subTest(settings=settings, interface=index):
                    data = bytes([settings[index]]) if index < len(settings) else b''
                    status = 0 if data else 4  # STALL for an absent interface
                    header = ctrl.pack(128, 10, 0x81, status, 0, index, len(data))
                    self.assertEqual(packet, header + data)

        self.hello()
        query()
        self.send(6, b'\x01')
        query()
        self.send(6, b'\x02')
        query()
        self.send(9, b'\x01\x01')
        query()
        self.send(3)
        query()
        self.process()
        check()
        self.metadata(1)
        self.assertEqual(self.packet(8, self.seq), b'\x00\x01')
        check(0)
        self.metadata(2)
        self.assertEqual(self.packet(8, self.seq), b'\x00\x02')
        check(0, 0)
        self.metadata(2, 1)
        self.assertEqual(self.packet(11, self.seq), b'\x00\x01\x01')
        check(0, 1)
        check()

    def across_configurations(self, requests, check):
        # Script both directions in memory. A full run can exceed the socket
        # buffer before the first reply is read, especially for 64 KiB OUTs.
        incoming, outgoing = io.BytesIO(), io.BytesIO()
        self.peer = SimpleNamespace(sendall=incoming.write, recv=outgoing.read)
        self.fixture = Fixture(SimpleNamespace(recv=incoming.read, sendall=outgoing.write))
        steps = (
            (None, b'', 0, 0),
            (6, b'\x01', 1, 0),
            (6, b'\x02', 2, 0),
            (9, b'\x01\x01', 2, 1),
            (9, b'\x01\x00', 2, 0),
            (9, b'\x01\x01', 2, 1),
            (6, b'\x02', 2, 0),  # Reselecting a configuration resets its alternate.
            (9, b'\x01\x01', 2, 1),
            (3, b'', 0, 0),
        )
        self.hello()
        for kind, data, _, _ in steps:
            if kind is not None:
                self.send(kind, data)
            for request, body in requests:
                self.send(request, body)
        incoming.seek(0)
        self.run_fixture()
        outgoing.seek(0)
        self.check_hello()
        for kind, _, config, alt in steps:
            if kind == 6:
                self.metadata(config)
                self.assertEqual(self.packet(8, self.seq), bytes([0, config]))
            if kind == 9:
                self.metadata(config, alt)
                self.assertEqual(self.packet(11, self.seq), bytes([0, 1, alt]))
            check(config, alt)
        self.assertEqual(outgoing.read(), b'')

    def test_standard_requests_need_active_interfaces_and_endpoints(self):
        ctrl = self.fixture.ctrl
        # GET_STATUS and CLEAR_FEATURE(ENDPOINT_HALT) must not confirm
        # endpoints lost after a switch or reset. EP0 remains available.
        targets = ((0x81, 0), (0x81, 1), (0x82, 0), (0x82, 0x80),
                   (0x82, 0x83), (0x82, 0x81), (0x02, 2), (0xa2, 0x83))

        def header(flags, index, present=True):
            incoming = flags & 0x80
            return ctrl.pack(incoming, 0 if incoming else 1, flags, 0 if present else 4,
                             0, index, 2 if incoming and present else 0)

        def check(config, alt):
            active = {0, 0x80}
            if config:
                active.add(0x83)
            if config == 1 or alt == 1:
                active.update((2, 0x81))
            for flags, index in targets:
                if flags == 0x81:
                    present = index < config
                else:
                    # A class request with the same number is not GET_STATUS.
                    present = flags in (0x02, 0x82) and index in active
                payload = bytes(2) if flags & 0x80 and present else b''
                self.assertEqual(self.packet(100, self.seq), header(flags, index, present) + payload)

        self.across_configurations([(100, header(f, i)) for f, i in targets], check)

    def test_ecm_filter_only_on_control_interface(self):
        ctrl = self.fixture.ctrl
        filters = ((0, 0), (1, 0), (256, 0), (0, 1))

        def check(config, alt):
            for index, length in filters:
                status = 0 if config == 2 and index == 0 and length == 0 else 4
                expected = ctrl.pack(0, 0x43, 0x21, status, 14, index, 0)
                self.assertEqual(self.packet(100, self.seq), expected)

        requests = [(100, ctrl.pack(0, 0x43, 0x21, 0, 14, i, n) + bytes(n)) for i, n in filters]
        self.across_configurations(requests, check)

    def test_link_notification_only_on_ecm_interrupt_in(self):
        endpoints = (0x03, 0x81, 0x83)

        def check(config, alt):
            for ep in endpoints:
                # Vendor mode also has 0x83, but no ECM control interface.
                status = 0 if config and ep == 0x83 else 2
                self.assertEqual(self.packet(17, self.seq), bytes([status, ep]))
                if config == 2 and ep == 0x83:
                    self.assertEqual(self.packet(103), bytes.fromhex('83000800a100010000000000'))
                self.assertEqual(self.packet(17, self.seq), bytes([status, ep]))

        self.across_configurations([(k, bytes([e])) for e in endpoints for k in (15, 16)], check)

    def test_bulk_out_tracks_data_alternate(self):
        bulk = struct.Struct('<BBHIH')

        def check(config, alt):
            enabled = config == 1 or alt == 1
            for high in (0, 1):
                expected = bulk.pack(2, 0, 1, 0, high) if enabled else bulk.pack(2, 2, 0, 0, 0)
                self.assertEqual(self.packet(101, self.seq), expected)

        requests = [(101, bulk.pack(2, 0, 1, 0, h) + bytes(1 + (h << 16))) for h in (0, 1)]
        self.across_configurations(requests, check)

    def test_high_speed_descriptors(self):
        self.hello()
        for value in (0x100, 0x200, 0x201, 0xff00):
            self.send(100, self.fixture.ctrl.pack(128, 6, 128, 0, value, 0, 9))
        self.process()
        for expected in (DEVICE, VENDOR, ECM, None):
            header = self.fixture.ctrl
            frame = self.packet(100, self.seq)
            _, _, _, status, _, _, length = header.unpack_from(frame)
            self.assertEqual(status, 4 if expected is None else 0)
            self.assertEqual(frame[header.size:], (expected or b'')[:9])
            self.assertEqual(length, len(frame) - header.size)
        self.assertEqual(len(DEVICE + VENDOR + ECM), 137)
        self.assertEqual(descriptor(0x303)[2:].decode('utf-16le'), '020000000012')
        self.assertEqual(descriptor(0x306)[2:].decode('utf-16le'), 'TEST-ONLY')

    def test_reject_short_and_legacy_hellos(self):
        for body in (bytes(67), struct.pack('<64sI', b'test', 0x32)):
            self.peer.sendall(struct.pack('<III', 0, len(body), 0) + body)
            with self.assertRaises(ValueError):
                self.fixture.run()

    def test_reject_oversized_packet_and_early_configuration(self):
        with self.assertRaises(ValueError):
            readn(self.peer, 1048577)
        self.peer.sendall(struct.pack('<IIIB', 6, 1, 0, 1))
        with self.assertRaises(ValueError):
            self.fixture.run()
        self.assertEqual(self.fixture.config, 0)


if __name__ == '__main__':
    unittest.main()
