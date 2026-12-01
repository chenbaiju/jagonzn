"""恢复守护策略反例；不启动守护或访问探针。"""
from pathlib import Path
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from native_watch import waiting,recovery_allowed
class Cases(unittest.TestCase):
    def test_only_unconfigured_waiting_state_can_restore(self):
        self.assertTrue(waiting(1,0,0))
        for row in [(2,0,0),(4,0,0),(1,1,0),(1,0,1),(1,1,1)]: self.assertFalse(waiting(*row))
    def test_limit_and_old_history(self):
        self.assertFalse(recovery_allowed([900,950,990],1000))
        self.assertTrue(recovery_allowed([900,950,990],5000))
    def test_clock_rollback_does_not_free_recovery_capacity(self):
        self.assertFalse(recovery_allowed([900,950,990],800))
if __name__=='__main__': unittest.main()
