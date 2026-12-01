"""防拆平台判读的模型兼容、原记录与事件身份反例；不访问服务。"""
import copy
import json
import struct
import unittest
from platform_tamper_cases import model_candidate,notice_line
from platform_uplink_cases import verify
from outbox_migration_review import crc8


class Cases(unittest.TestCase):
    def test_notice_rule_requires_manual_clear_for_all_valid_values(self):
        from platform_uplink_cases import SDK
        rule=json.loads((SDK/'models/jg_m01_tamper_alarm.template.json').read_text(encoding='utf-8'))
        self.assertEqual((rule['clearOperator'],rule['clearThreshold']),('LT',0))
        model=model_candidate()
        prop=next(p for p in model['properties'] if p['propertyKey']=='tamperNotice')
        self.assertEqual((prop['minimumValue'],prop['maximumValue']),(0,1))
        self.assertFalse(any(v<rule['clearThreshold'] for v in (0,1)))

    def test_candidate_preserves_full_command_surface_and_separates_occurrence(self):
        model=model_candidate()
        self.assertEqual([len(model[k]) for k in ('properties','events','commands')],[7,5,15])
        self.assertEqual(sum(x['propertyKey']=='tamperNotice' for x in model['properties']),1)
        self.assertNotIn('tamperActive',{x['propertyKey'] for x in model['properties']})
        self.assertIn('cancelLockAlarm',{x['commandKey'] for x in model['commands']})

    def test_notice_input_has_explicit_tamper_flag_original_utc_and_crc(self):
        text=notice_line('01a13db4-2698-7de0-b1cf-bdf692098c9d',1792368000,10)
        kind,source,hexadecimal,flags=text.split()
        raw=bytes.fromhex(hexadecimal)
        self.assertEqual(kind,'record')
        self.assertEqual(flags,'4')
        self.assertEqual(len(raw),16)
        self.assertEqual(struct.unpack_from('<II',raw),(1792368000,10))
        self.assertEqual(raw[8:15],bytes(7))
        self.assertEqual(crc8(raw[:15]),raw[15])

    def test_real_platform_verifier_accepts_only_exact_tamper_event(self):
        body=dict(messageId='message',modelVersion='1.0.0',occurredAt='2026-10-20T00:00:00Z',
                  params=dict(sourceRecordId='source',rawPath=8,rawState=1,unlockCount=10))
        event=dict(body,eventKey='tamperNotice',thingModelVersionId='frozen-model',eligibility='CURRENT',level='WARNING')
        state=dict(projectId='p',deviceId='d',model=dict(versionNumber='1.0.0',id='frozen-model'))
        class ReadOnly:
            def __init__(self,row):self.row=row
            def request(self,path):
                if '/events?' in path:return dict(items=[self.row],nextCursor=None)
                if path.endswith('/events/message'):return self.row
                if path.endswith('/shadow'):return dict(reported=None)
                raise AssertionError(path)
        result=verify(ReadOnly(event),state,[dict(kind=5,body=body)])
        self.assertEqual(result['eventDetailsMatched'],1)
        for field,value in [('eventKey','abnormalOpen'),('thingModelVersionId','old'),('eligibility','HISTORY_ONLY'),('level','INFO')]:
            bad=copy.deepcopy(event);bad[field]=value
            with self.subTest(field=field),self.assertRaises(ValueError):
                verify(ReadOnly(bad),state,[dict(kind=5,body=body)])

    def test_null_shadow_is_not_accepted_after_property_report(self):
        body=dict(messageId='property',modelVersion='1.0.0',occurredAt='2026-10-20T00:00:00Z',payload=dict(tamperNotice=1))
        state=dict(projectId='p',deviceId='d',model=dict(versionNumber='1.0.0',id='frozen-model'))
        class ReadOnly:
            def request(self,path):
                if '/events?' in path:return dict(items=[],nextCursor=None)
                if '/telemetry/property?' in path:return dict(items=[dict(ts=body['occurredAt'],value=1,
                    dataType='NUMBER',modelVersion='1.0.0',thingModelVersionId='frozen-model')],nextCursor=None)
                if path.endswith('/shadow'):return dict(reported=None)
                raise AssertionError(path)
        with self.assertRaisesRegex(ValueError,'属性已上报但当前影子为空'):
            verify(ReadOnly(),state,[dict(kind=0,body=body)])


if __name__=='__main__':unittest.main()
