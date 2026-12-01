import json
import tempfile
import unittest
from pathlib import Path
from layout4_native_install import DurableJournal, require_unprotected_slib_state
from at32_flash_protection import UOB, EPPS, SLIB0, SLIB1, SLIB_RANGE


class Tests(unittest.TestCase):
    def test_protected_or_foreign_device_never_qualifies_for_native_loader(self):
        class Gate:
            current = {'halted': True, 'watchdogsFrozen': True, 'protected': False,
                       'slibEnabled': True, 'uidSha256': 'a' * 64}
            def state(self): return dict(self.current)
            def read32(self, address):
                return {UOB: 0x03fffffc, EPPS: 0xffffffff, SLIB0: 8, SLIB1: SLIB_RANGE}[address]
            def read_memory(self, address, count): return b'\xa5\x5a' + b'\xff' * 14
        gate = Gate()
        self.assertFalse(require_unprotected_slib_state(gate, 'a' * 64)['protected'])
        for changes in ({'protected': True}, {'halted': False}, {'watchdogsFrozen': False},
                        {'uidSha256': 'b' * 64}, {'slibEnabled': False}):
            gate.current = {**Gate.current, **changes}
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_unprotected_slib_state(gate, 'a' * 64)

    def test_journal_flushes_intent_and_rejects_bad_order_without_appending(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'events.jsonl'
            journal = DurableJournal(path, 'a' * 64)
            try:
                journal.record('prepared')
                journal.record('erase-requested')
                with self.assertRaises(ValueError): journal.record('protected')
                rows = [json.loads(line) for line in path.read_text(encoding='utf-8').splitlines()]
                self.assertEqual([r['stage'] for r in rows], ['prepared', 'erase-requested'])
                self.assertTrue(all(set(r) == {'stage', 'targetSha256'} for r in rows))
            finally:
                journal.close()


if __name__ == '__main__': unittest.main()
