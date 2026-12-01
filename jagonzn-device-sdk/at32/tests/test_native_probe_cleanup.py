"""复现失效管道的清理边界；不创建进程、不连接探针。"""
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from native_probe import Commander


class CleanupTests(unittest.TestCase):
    def probe(self, *, running=False, remains_running=False):
        probe = Commander.__new__(Commander)
        probe.closed = False
        probe.process = Mock()
        probe.process.poll.side_effect = [None if running else 0, None if remains_running else 0]
        probe.reader = Mock()
        return probe

    def test_pipe_close_error_preserves_original_failure_and_closes_other_pipe(self):
        probe = self.probe()
        probe.process.stdin.close.side_effect = OSError(22, 'invalid pipe')
        original = RuntimeError('original transport failure')
        with self.assertRaises(RuntimeError) as caught:
            try:
                raise original
            finally:
                probe.close()
        self.assertIs(caught.exception, original)
        self.assertEqual(probe.close_errors, ['stdin_close_failed'])
        probe.process.stdout.close.assert_called_once_with()

    def test_successful_exit_only_sends_exit_and_cleanup_is_idempotent(self):
        probe = self.probe(running=True)
        probe.close()
        probe.close()
        probe.process.stdin.write.assert_called_once_with(b'exit\n')
        probe.process.wait.assert_called_once_with(timeout=3)
        probe.process.kill.assert_not_called()
        self.assertEqual(probe.close_errors, [])

    def test_closed_input_uses_bounded_process_termination(self):
        probe = self.probe(running=True)
        probe.process.stdin.write.side_effect = ValueError('closed stream')
        probe.close()
        probe.process.kill.assert_called_once_with()
        probe.process.wait.assert_called_once_with(timeout=3)
        self.assertEqual(probe.close_errors, ['graceful_exit_failed'])
        probe.process.stdout.close.assert_called_once_with()

    def unkillable(self):
        probe = self.probe(running=True, remains_running=True)
        probe.process.stdin.write.side_effect = BrokenPipeError()
        probe.process.kill.side_effect = OSError('cannot kill')
        probe.process.wait.side_effect = subprocess.TimeoutExpired('fake', 3)
        return probe

    def test_unconfirmed_exit_is_reported_without_entering_blocking_pipe_close(self):
        probe = self.unkillable()
        with self.assertRaisesRegex(RuntimeError, '进程未确认退出'):
            probe.close()
        self.assertIn('process_exit_unconfirmed', probe.close_errors)
        probe.process.stdin.close.assert_not_called()
        probe.process.stdout.close.assert_not_called()

    def test_termination_failure_does_not_replace_an_active_operation_error(self):
        probe = self.unkillable()
        original = OSError('target operation failed')
        with self.assertRaises(OSError) as caught:
            try:
                raise original
            finally:
                probe.close()
        self.assertIs(caught.exception, original)
        self.assertIn('process_exit_unconfirmed', probe.close_errors)

    def test_reader_join_and_output_close_errors_do_not_skip_input_cleanup(self):
        probe = self.probe()
        probe.reader.join.side_effect = RuntimeError('unstarted thread')
        probe.process.stdout.close.side_effect = OSError(22, 'invalid pipe')
        probe.close()
        probe.process.stdin.close.assert_called_once_with()
        self.assertEqual(probe.close_errors, ['reader_join_failed', 'stdout_close_failed'])


if __name__ == '__main__':
    unittest.main()
