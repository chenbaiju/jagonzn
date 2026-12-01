"""同目标首次启动前恢复规划只接受可证明的中间态。"""
import unittest
from layout4_recovery_review import review,sha


class Cases(unittest.TestCase):
    def setUp(self):
        self.target=bytes([0x55])*0x20000;self.blank=b'\xff'*0x20000
        self.args=dict(expected_target_sha=sha(self.target),expected_uid_sha='a'*64,observed_uid_sha='a'*64,
                       protected=False,slib_enabled=False,activation_may_have_occurred=False,same_session_proven=True)

    def test_preboot_plan_orders_metadata_and_boot_last(self):
        r=review(self.target,self.blank,**self.args); offsets=[x['offset'] for x in r['pages']]
        self.assertEqual(len(offsets),128);self.assertEqual(offsets[-8:],list(range(0,0x2000,1024)))
        self.assertLess(offsets.index(0x1fc00),offsets.index(0x1e800))
        self.assertFalse(r['executable']);self.assertFalse(r['flashExecuted']);self.assertTrue(r['mustKeepHalted'])

    def test_partial_programming_can_only_match_exact_target_bits(self):
        observed=bytearray(self.blank);observed[0x2000]=0x7f
        self.assertEqual(review(self.target,bytes(observed),**self.args)['pages'][0]['offset'],0x2000)
        observed[0x2000]=0x00
        with self.assertRaisesRegex(ValueError,'不兼容'):review(self.target,bytes(observed),**self.args)
        self.assertEqual(review(self.target,self.target,**self.args)['pages'],[])

    def test_protection_unknown_activation_or_foreign_identity_fail_closed(self):
        for change in ({'protected':True},{'slib_enabled':True},{'activation_may_have_occurred':True},
                       {'same_session_proven':False},{'observed_uid_sha':'b'*64},{'protected':None},
                       {'expected_target_sha':'0'*64}):
            with self.subTest(change=change),self.assertRaises(ValueError):
                review(self.target,self.blank,**{**self.args,**change})


if __name__=='__main__':unittest.main()
