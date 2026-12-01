"""编排测试使用替身；没有运行实际控制器或烧录。"""
import unittest
from unittest.mock import patch
import layout4_install_execute as module


class Unlock:
    fail = None
    def __init__(self, *args): self.stage = 'new'
    def verify_before_erase(self):
        if self.fail == 'verify': raise RuntimeError('verify')
    def disable_slib(self):
        if self.fail == 'slib': raise RuntimeError('slib')
        self.stage = 'slib-disabled'
    def disable_low_fap(self):
        if self.fail == 'fap': raise RuntimeError('fap')
        self.stage = 'unprotected'


class Rebuild:
    fail = None
    def __init__(self, *args): pass
    def write(self):
        if self.fail: raise RuntimeError('write')
        return {'fullReadbackMatches': True}


class Protection:
    fail = None
    fap_active = True
    def __init__(self, *args): self.stage = 'new'
    def verify_installed_target(self):
        if self.fail == 'verify': raise RuntimeError('verify')
    def enable_slib(self, password):
        if self.fail == 'slib': raise RuntimeError('slib')
    def verify_slib_after_reset(self):
        if self.fail == 'reset': raise RuntimeError('reset')
    def enable_low_read_protection(self):
        self.stage = 'low-protection-active-awaiting-power-cycle' if self.fap_active else 'low-protection-awaiting-power-cycle'
    def verify_low_protection_effective(self): raise AssertionError('already active')


class IO:
    def read_memory(self, address, size): return b'\xa5\x5a' + b'\xff' * 14
    def reset_halt(self): pass


class Tests(unittest.TestCase):
    def setUp(self):
        Unlock.fail = Rebuild.fail = Protection.fail = None
        Protection.fap_active = True
        self.patches = [patch.object(module, 'UnprotectSession', Unlock),
                        patch.object(module, 'RebuildSession', Rebuild),
                        patch.object(module, 'ProtectionSession', Protection)]
        for p in self.patches: p.start()
        self.addCleanup(lambda: [p.stop() for p in reversed(self.patches)])

    def run_install(self, events):
        return module.execute(IO(), b'x', 'a' * 64, 'b' * 64, 123, 456, events.append)

    def test_order_and_no_activation(self):
        events = []
        receipt = self.run_install(events)
        self.assertEqual(events, ['prepared', 'erase-requested', 'unprotected', 'writing',
                                  'image-verified', 'protection-requested', 'power-cycle-required'])
        self.assertFalse(receipt['activationRequested'])
        self.assertTrue(receipt['powerCycleRequired'])

    def test_fap_pending_is_not_claimed_active_or_retried(self):
        Protection.fap_active = False
        events = []
        receipt = self.run_install(events)
        self.assertEqual(events[-1], 'power-cycle-required')
        self.assertFalse(receipt['lowFapActiveBeforePowerCycle'])
        self.assertTrue(receipt['lowFapMustVerifyAfterPowerCycle'])

    def test_failure_stops_at_intent(self):
        for where, expected in (('verify', 'prepared'), ('slib', 'erase-requested'), ('fap', 'erase-requested')):
            Unlock.fail = where
            events = []
            with self.subTest(where=where), self.assertRaises(RuntimeError): self.run_install(events)
            self.assertEqual(events[-1], expected)
        Unlock.fail = None
        Rebuild.fail = 'write'
        events = []
        with self.assertRaises(RuntimeError): self.run_install(events)
        self.assertEqual(events[-1], 'writing')
        Rebuild.fail = None
        Protection.fail = 'slib'
        events = []
        with self.assertRaises(RuntimeError): self.run_install(events)
        self.assertEqual(events[-1], 'protection-requested')


if __name__ == '__main__': unittest.main()
