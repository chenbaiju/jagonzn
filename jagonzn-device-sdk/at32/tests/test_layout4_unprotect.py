"""解除保护状态机的模拟；不代表实际F415控制器已验证。"""
import hashlib
import struct
import unittest
from layout4_unprotect import UnprotectSession
from at32_flash_protection import FLASH, STS, CTRL, UOB, EPPS, SLIB0, SLIB1, MISC, CRM, OPTIONS, DHCSR, DEBUG, SLIB_RANGE


class FakeIO:
    def __init__(self):
        self.uid = bytes(range(12))
        self.registers = {DHCSR: 1 << 17, DEBUG: 0x300, STS: 0, CTRL: 0x80, CRM: 0,
                          UOB: 0x03fffffe, EPPS: 0xffffffff, SLIB0: 8, SLIB1: SLIB_RANGE, MISC: 0}
        self.events = []
        self.password_ok = True
        self.phase = None
        self.fail_write = None

    def read32(self, address):
        if address in (0x1ffff7e8, 0x1ffff7ec, 0x1ffff7f0):
            return struct.unpack_from('<I', self.uid, address - 0x1ffff7e8)[0]
        return self.registers[address]

    def write32(self, address, value):
        self.events.append(('write32', address, value))
        if address == self.fail_write:
            raise RuntimeError('injected write failure')
        if address == CRM:
            self.registers[CRM] = value | 2
        elif address == STS:
            self.registers[STS] = 0
        elif address == FLASH + 4 and value == 0xcdef89ab:
            self.registers[CTRL] &= ~0x80
        elif address == FLASH + 8 and value == 0xcdef89ab:
            self.registers[CTRL] |= 0x200
        elif address == CTRL:
            self.registers[CTRL] = value
        elif address == FLASH + 0x7c:
            self.registers[MISC] = 2 if self.password_ok else 1
            self.phase = 'slib' if self.password_ok else None

    def write16(self, address, value):
        self.events.append(('write16', address, value))
        if (address, value) != (OPTIONS, 0xa5):
            raise ValueError('unexpected option write')
        self.phase = 'fap'

    def reset_halt(self):
        self.events.append(('reset_halt',))
        if self.phase == 'slib':
            self.registers[SLIB0] = self.registers[SLIB1] = 0
        elif self.phase == 'fap':
            self.registers[UOB] = 0x03fffffc
        self.phase = None
        self.registers[CTRL] = 0x80

    def read_memory(self, address, size):
        assert (address, size) == (OPTIONS, 16)
        return b'\xa5\x5a' + b'\xff' * 14


class Tests(unittest.TestCase):
    def make(self):
        io = FakeIO()
        session = UnprotectSession(io, hashlib.sha256(io.uid).hexdigest(), 0x12345678)
        return io, session

    def test_expected_order_and_uid_after_erase(self):
        io, session = self.make()
        session.verify_before_erase()
        session.disable_slib()
        session.disable_low_fap()
        self.assertEqual(session.stage, 'unprotected')
        self.assertEqual(sum(e[0] == 'reset_halt' for e in io.events), 2)
        self.assertLess(io.events.index(('write32', FLASH + 0x7c, 0x12345678)),
                        io.events.index(('write16', OPTIONS, 0xa5)))
        with self.assertRaises(ValueError):
            session.disable_low_fap()

    def test_wrong_password_does_not_touch_options_and_no_retry(self):
        io, session = self.make()
        io.password_ok = False
        session.verify_before_erase()
        with self.assertRaises(RuntimeError):
            session.disable_slib()
        self.assertFalse(any(e[0] == 'write16' for e in io.events))
        with self.assertRaises(ValueError):
            session.disable_slib()

    def test_unexpected_hardware_or_uid_stops(self):
        io, session = self.make()
        io.registers[SLIB1] = 0
        with self.assertRaises(ValueError):
            session.verify_before_erase()
        self.assertEqual(io.events, [])
        io, session = self.make()
        session.verify_before_erase()
        session.disable_slib()
        io.uid = b'Z' * 12
        with self.assertRaisesRegex(RuntimeError, 'UID'):
            session.disable_low_fap()
        self.assertEqual(session.stage, 'fap-requested')

    def test_io_failure_does_not_advance_or_retry(self):
        io, session = self.make()
        session.verify_before_erase()
        io.fail_write = FLASH + 0x7c
        with self.assertRaises(RuntimeError):
            session.disable_slib()
        self.assertEqual(session.stage, 'slib-requested')
        with self.assertRaises(ValueError):
            session.disable_slib()

    def test_busy_timeout_and_running_cpu_refuse_password_write(self):
        io = FakeIO()
        ticks = iter((0, 1, 2, 4))
        session = UnprotectSession(io, hashlib.sha256(io.uid).hexdigest(), 123,
                                   clock=lambda: next(ticks), sleep=lambda _: None)
        session.verify_before_erase()
        io.registers[STS] = 1
        with self.assertRaises(TimeoutError): session.disable_slib()
        self.assertFalse(any(e[1:2] == (FLASH + 0x7c,) for e in io.events))
        io, session = self.make()
        session.verify_before_erase()
        io.registers[DHCSR] = 0
        with self.assertRaises(RuntimeError): session.disable_slib()
        self.assertEqual(io.events, [])

    def test_nondefault_options_or_flash_error_stop(self):
        io, session = self.make()
        io.registers[UOB] = 0x03fffffa
        with self.assertRaises(ValueError): session.verify_before_erase()
        io, session = self.make()
        session.verify_before_erase()
        io.registers[STS] = 0x10
        with self.assertRaises(RuntimeError): session.disable_slib()
        self.assertEqual(io.events, [])

    def test_auto_unsecured_fap_checks_uid_before_disabling_slib(self):
        io, session = self.make()
        io.registers[UOB] = 0x03fffffc
        session.verify_before_erase()
        session.disable_slib()
        self.assertEqual(session.stage, 'unprotected')
        self.assertFalse(any(e[0] == 'write16' for e in io.events))
        io, session = self.make()
        io.registers[UOB] = 0x03fffffc
        io.uid = b'Z' * 12
        with self.assertRaisesRegex(RuntimeError, 'UID'): session.verify_before_erase()
        self.assertEqual(io.events, [])


if __name__ == '__main__':
    unittest.main()
