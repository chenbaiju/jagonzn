"""安装日志必须保守解释，不能凭日志单独授权写入或复用种子。"""
import unittest
from layout4_install_journal import assess, STAGES


class JournalTests(unittest.TestCase):
    def test_each_interruption_is_conservative(self):
        target = 'a' * 64
        for index, stage in enumerate(STAGES):
            events = [{'stage': x, 'targetSha256': target} for x in STAGES[:index + 1]]
            result = assess(events, target)
            self.assertEqual(result['stage'], stage)
            self.assertEqual(result['eraseIntentRecorded'], index > 0)
            self.assertTrue(result['eraseMayHaveOccurred'])
            self.assertTrue(result['protectionMayHaveChanged'])
            self.assertTrue(result['activationMayHaveOccurred'])
            self.assertFalse(result['sameSessionAndNoActivationProven'])
            self.assertFalse(result['executable'])
        self.assertTrue(result['activationMayHaveOccurred'])

    def test_rejects_gaps_replay_unknown_and_changed_target(self):
        target = 'a' * 64
        event = lambda stage: {'stage': stage, 'targetSha256': target}
        for events in ([], [event('writing')], [event('prepared'), event('writing')],
                       [event('prepared'), event('prepared')], [event('prepared'), event('unknown')],
                       [event('prepared'), {'stage': 'erase-requested', 'targetSha256': 'b' * 64}],
                       [dict(event('prepared'), secret='must-not-be-logged')]):
            with self.subTest(events=events), self.assertRaises(ValueError):
                assess(events, target)


if __name__ == '__main__':
    unittest.main()
