"""显式测试板参考电压例外的范围；不连接实物。"""
import sys
from pathlib import Path
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from native_probe import reference_exception

class Cases(unittest.TestCase):
    def setUp(self):
        self.approval=dict(explicitUserAuthorization=True,candidateAppSha256='d460365359f9b5febaa5c9cafd3d9661b127ddd911bf028114b91fdb612fc700',measuredBoardVdd=3.364,measuredJ2Vtref=3.746)
    def test_default_never_grants_exception(self):
        self.assertFalse(reference_exception(3.746,None))
    def test_exact_authorized_measurement_range(self):
        for value in (3.683,3.746):self.assertTrue(reference_exception(value,self.approval))
    def test_outside_reported_window_or_invalid_numbers_rejected(self):
        for value in (3.85,3.60,float('nan'),float('inf')):
            with self.assertRaises(ValueError):reference_exception(value,self.approval)
    def test_no_overvoltage_board_or_missing_actual_measurement(self):
        for key,value in [('measuredBoardVdd',3.7),('measuredBoardVdd',None),('measuredJ2Vtref',3.9)]:
            row=dict(self.approval);row[key]=value
            with self.assertRaises(ValueError):reference_exception(3.746,row)
    def test_authority_and_candidate_required(self):
        for key,value in [('explicitUserAuthorization',False),('candidateAppSha256','')]:
            row=dict(self.approval);row[key]=value
            with self.assertRaises(ValueError):reference_exception(3.746,row)

if __name__=='__main__':unittest.main()
