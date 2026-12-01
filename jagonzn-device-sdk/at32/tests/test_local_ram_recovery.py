"""自动置备边界回归；不连接实物或读取真实凭据。"""
import importlib.util
import json
from datetime import datetime, timezone
from pathlib import Path
import struct
import tempfile
import types
import unittest
from unittest.mock import Mock, patch

spec = importlib.util.spec_from_file_location("recovery", Path(__file__).parents[1] / "tools/local_ram_recovery.py")
recovery = importlib.util.module_from_spec(spec)
spec.loader.exec_module(recovery)


class RecoveryTests(unittest.TestCase):
    def setUp(self):
        self.identity = dict(deviceId="device", credentialId="credential", projectKey="project",
                             deviceKey="device", clientId="client")
        self.credential = dict(deviceId="device", id="credential", plainSecret="ab" * 32)
        self.anchor = dict(hostname="local.test", dn="3000", point="04" + "11" * 64)

    def blob(self, entropy=b"a" * 32):
        return recovery.config_blob(self.identity, self.credential, self.anchor,
                                    "192.168.1.99", 18883, 1791600000, entropy)

    def test_fresh_seed_and_marker_written_last(self):
        first, second = self.blob(), self.blob(b"b" * 32)
        self.assertEqual(len(first), 700)
        self.assertEqual(struct.unpack_from("<I", first)[0], 0)
        self.assertEqual(first[:345], second[:345])
        self.assertNotEqual(first[345:377], second[345:377])
        self.assertEqual(first[280:344], b"ab" * 32)

    def test_other_device_credential_rejected(self):
        self.credential["deviceId"] = "other"
        with self.assertRaises(ValueError): self.blob()

    def test_rotated_credential_rejected(self):
        self.credential["id"] = "other"
        with self.assertRaises(ValueError): self.blob()

    def test_zero_seed_rejected(self):
        with self.assertRaises(ValueError): self.blob(bytes(32))

    def test_oversized_identity_rejected(self):
        self.identity["projectKey"] = "x" * 65
        with self.assertRaises(ValueError): self.blob()

    def test_only_waiting_running_cpu_is_restored(self):
        sample = "20000004 = 00000001\n20000110 = 00000000\nCPU is not halted."
        self.assertTrue(recovery.needs_restore(sample))
        self.assertFalse(recovery.needs_restore(sample.replace("00000001", "00000004")))
        self.assertFalse(recovery.needs_restore(sample.replace("00000000", "544C4331")))
        self.assertFalse(recovery.needs_restore(sample.replace("CPU is not halted.", "CPU is halted.")))

    def test_failed_read_is_not_zero_config(self):
        with self.assertRaises(ValueError): recovery.needs_restore("Could not read memory.")

    def test_live_transport_skips_probe_only_for_bound_lock(self):
        sample = '  TCP  192.168.1.99:18883  192.168.1.138:50000  ESTABLISHED\n'
        self.assertTrue(recovery.transport_present(sample, '192.168.1.99', 18883, '192.168.1.138'))
        self.assertFalse(recovery.transport_present(sample, '192.168.1.99', 18883, '192.168.1.139'))
        self.assertFalse(recovery.transport_present(sample, '192.168.1.99', 8883, '192.168.1.138'))
        self.assertFalse(recovery.transport_present(sample.replace('ESTABLISHED', 'TIME_WAIT'),
                                                   '192.168.1.99', 18883, '192.168.1.138'))

    def test_wrong_image_never_contacts_probe(self):
        with tempfile.TemporaryDirectory() as directory:
            image = Path(directory) / "image.bin"
            image.write_bytes(b"wrong")
            instance = object.__new__(recovery.Recovery)
            instance.args = types.SimpleNamespace(binary=image)
            instance.call = Mock()
            with self.assertRaises(ValueError): instance.verify_firmware()
            instance.call.assert_not_called()

    def test_09_waiting_uses_its_own_config_address(self):
        sample = "20000004 = 00000001\n20000128 = 00000000\nCPU is not halted."
        self.assertTrue(recovery.needs_restore(sample, recovery.PROFILES['09'][2]))
        with self.assertRaises(ValueError): recovery.needs_restore(sample)

    def test_candidate_choice_does_not_inherit_other_layout(self):
        image = bytes(52456)
        with patch.object(recovery.hashlib, 'sha256') as sha:
            sha.return_value.hexdigest.return_value = recovery.PROFILES['09'][1]
            self.assertEqual(recovery.candidate_profile(image, '09')[2], 0x20000128)
            with self.assertRaises(ValueError): recovery.candidate_profile(image)
            with self.assertRaises(ValueError): recovery.candidate_profile(image, 'other')

    def test_same_length_different_image_rejected(self):
        with self.assertRaises(ValueError): recovery.candidate_profile(bytes(52456), '09')

    def test_restart_preserves_hourly_restore_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'events.jsonl'
            records = [{'at': datetime.fromtimestamp(1791600000-age, timezone.utc).isoformat(),
                        'event': 'ram_restored'} for age in (3600, 3599, 10, 1)]
            path.write_text('\n'.join(json.dumps(row) for row in records), encoding='utf-8')
            restored = recovery.restore_history(path, 1791600000, 5000)
            self.assertEqual(len(restored), 3)
            instance = object.__new__(recovery.Recovery)
            instance.restores = restored
            instance.verify_firmware = Mock()
            with patch.object(recovery.time, 'monotonic', return_value=5000):
                with self.assertRaises(RuntimeError): instance.restore()
            instance.verify_firmware.assert_not_called()

    def test_corrupt_restore_history_does_not_reset_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'events.jsonl'
            path.write_text('invalid', encoding='utf-8')
            with self.assertRaises(ValueError): recovery.restore_history(path, 1791600000, 5000)

    def test_09_configured_idle_observation_uses_09_address(self):
        with tempfile.TemporaryDirectory() as directory:
            instance = object.__new__(recovery.Recovery)
            instance.root = Path(directory)
            instance.workspace = instance.root / 'private'
            instance.workspace.mkdir()
            instance.lock = Mock()
            instance.args = types.SimpleNamespace(candidate='09', exercise_reset=False,
                broker_ip='192.168.1.99', device_ip='192.168.1.24', port=18884, interval=15)
            instance.profile = recovery.PROFILES['09']
            instance.call = Mock(return_value='20000004 = 00000002\n20000128 = 544C4331\nCPU is not halted.')
            instance.verify_firmware = Mock()
            instance.restore = Mock()
            instance.event = Mock()
            with patch.object(recovery.subprocess, 'run', return_value=types.SimpleNamespace(stdout=b'')), \
                 patch.object(recovery.time, 'sleep', side_effect=lambda _: (instance.root/'stop.request').write_text('stop')):
                instance.run()
            instance.event.assert_any_call('observed', phase=2, ready=True)
            instance.restore.assert_not_called()

    def test_normal_start_with_live_transport_never_touches_probe(self):
        with tempfile.TemporaryDirectory() as directory:
            instance = object.__new__(recovery.Recovery)
            instance.root = Path(directory)
            instance.workspace = instance.root / 'private'
            instance.workspace.mkdir()
            instance.lock = Mock()
            instance.args = types.SimpleNamespace(candidate='09', exercise_reset=False,
                broker_ip='192.168.1.99', device_ip='192.168.1.24', port=18884, interval=15)
            instance.profile = recovery.PROFILES['09']
            instance.call = Mock()
            instance.verify_firmware = Mock()
            instance.event = Mock()
            connected = b' TCP  192.168.1.99:18884  192.168.1.24:50000  ESTABLISHED\n'
            with patch.object(recovery.subprocess, 'run', return_value=types.SimpleNamespace(stdout=connected)), \
                 patch.object(recovery.time, 'sleep', side_effect=lambda _: (instance.root/'stop.request').write_text('stop')):
                instance.run()
            instance.call.assert_not_called()
            instance.verify_firmware.assert_not_called()
            instance.event.assert_any_call('transport_present', probeSkipped=True)


if __name__ == "__main__": unittest.main()
