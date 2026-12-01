"""防拆来源只能由当前模型的精确事件身份证明；不访问平台或确认实板来源。"""
import copy
import unittest
from outbox_proof import prove_source

class Cases(unittest.TestCase):
    def setUp(self):
        self.identity=dict(projectId='project',deviceId='device',model=dict(versionNumber='1.3.0',id='version'))
        self.body=dict(messageId='message',modelVersion='1.3.0',occurredAt='2026-10-19T04:00:00Z',
                       params=dict(sourceRecordId='source',rawPath=8,rawState=1,unlockCount=10))
        self.source=dict(sourceRecordId='source',convertResult=1,messages=[dict(kind=5,body=self.body)])
        self.event=dict(self.body,eventKey='tamperNotice',thingModelVersionId='version',eligibility='CURRENT',level='WARNING')
    def api(self,event):
        class ReadOnlyApi:
            def request(_,path):
                assert path=='/api/v1/projects/project/devices/device/events/message'
                return event
        return ReadOnlyApi()
    def test_exact_tamper_event_is_proven_without_changing_source(self):
        before=copy.deepcopy(self.source)
        proof=prove_source(self.api(self.event),self.identity,self.source)
        self.assertTrue(proof['allBusinessFactsPresent'])
        self.assertEqual(proof['proof'],[dict(kind='event-exact-message-id',messageId='message')])
        self.assertEqual(self.source,before)
    def test_replay_or_inferred_recovery_does_not_substitute_exact_event(self):
        for key,value in [('messageId','other'),('eventKey','abnormalOpen'),('modelVersion','1.0.0'),
                          ('thingModelVersionId','old'),('eligibility','HISTORY_ONLY'),('level','INFO')]:
            with self.subTest(key=key):
                bad=dict(self.event);bad[key]=value
                with self.assertRaises(ValueError):prove_source(self.api(bad),self.identity,self.source)
        bad=copy.deepcopy(self.event);bad['params']['tamperActive']=False
        with self.assertRaises(ValueError):prove_source(self.api(bad),self.identity,self.source)
    def test_unknown_time_source_cannot_be_released(self):
        bad=dict(self.source,convertResult=-1,messages=[])
        with self.assertRaises(ValueError):prove_source(self.api(self.event),self.identity,bad)
    def test_old_source_is_not_relabelled_when_binding_changes(self):
        old=copy.deepcopy(self.source)
        old['messages'][0]['body']['modelVersion']='1.0.0'
        before=copy.deepcopy(old)
        class NoRequests:
            def request(_,path):
                raise AssertionError('模型不匹配必须在读取平台前拒绝')
        with self.assertRaisesRegex(ValueError,'来源与绑定模型版本不同'):
            prove_source(NoRequests(),self.identity,old)
        self.assertEqual(old,before)
    def test_quarantine_is_not_released_by_a_new_model_binding(self):
        for result in (-1,0):
            with self.subTest(convertResult=result):
                old=dict(self.source,convertResult=result,messages=[])
                before=copy.deepcopy(old)
                with self.assertRaisesRegex(ValueError,'未知/隔离来源不得释放'):
                    prove_source(self.api(self.event),self.identity,old)
                self.assertEqual(old,before)
