import hashlib
import unittest
from layout4_rebuild import RebuildSession


class FakeIO:
    def __init__(self, uid):
        self.memory = bytearray(b'\xff' * 0x20000)
        self.current = {'halted': True, 'watchdogsFrozen': True, 'protected': False,
                        'slibEnabled': False, 'uidSha256': uid}
        self.calls = []
        self.fail = None

    def state(self): return dict(self.current)
    def read_flash(self, offset, count): return bytes(self.memory[offset:offset + count])
    def write_page(self, offset, data):
        self.calls.append(offset)
        self.memory[offset:offset + len(data)] = data
        if self.fail == 'write': raise RuntimeError('injected failure')
        if self.fail == 'run': self.current['halted'] = False
        if self.fail == 'corrupt': self.memory[offset] ^= 1


class Tests(unittest.TestCase):
    def make(self):
        target = bytearray(b'\xff' * 0x20000)
        for offset in (0, 0x2000, 0x1e800, 0x1fc00): target[offset] = 0
        target = bytes(target)
        uid = 'a' * 64
        io = FakeIO(uid)
        return io, RebuildSession(io, target, hashlib.sha256(target).hexdigest(), uid)

    def test_order_and_full_verification(self):
        io, session = self.make()
        result = session.write()
        self.assertEqual(io.calls, [0x2000, 0x1fc00, 0x1e800, 0])
        self.assertTrue(result['fullReadbackMatches'])
        self.assertEqual(session.stage, 'image-verified')
        with self.assertRaises(ValueError): session.write()

    def test_dirty_flash_and_bad_state_stop_before_write(self):
        for problem in ('dirty', 'uid', 'running', 'protected'):
            io, session = self.make()
            if problem == 'dirty': io.memory[0] = 0
            if problem == 'uid': io.current['uidSha256'] = 'b' * 64
            if problem == 'running': io.current['halted'] = False
            if problem == 'protected': io.current['protected'] = True
            with self.subTest(problem=problem), self.assertRaises(ValueError): session.write()
            self.assertEqual(io.calls, [])

    def test_interruption_or_corruption_cannot_auto_retry(self):
        for failure in ('write', 'run', 'corrupt'):
            io, session = self.make()
            io.fail = failure
            with self.subTest(failure=failure), self.assertRaises(RuntimeError): session.write()
            self.assertFalse(session.written[-1]['verified'])
            with self.assertRaises(ValueError): session.write()


if __name__ == '__main__': unittest.main()
