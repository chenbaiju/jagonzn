"""按正常平台API证明完整来源的事件ID及属性业务语义；不是PUBACK确认。"""
import urllib.parse
import json
from datetime import datetime,timedelta

EVENTS={1:'doorChanged',2:'unlockRecord',3:'abnormalOpen',4:'passwordTrialLimit',5:'tamperNotice'}

def equal(actual,expected):
    if isinstance(expected,dict):
        return isinstance(actual,dict) and actual.keys()==expected.keys() and all(equal(actual[k],v) for k,v in expected.items())
    if type(expected) is bool: return type(actual) is bool and actual==expected
    if type(expected) in (int,float): return type(actual) in (int,float) and actual==expected
    return type(actual) is type(expected) and actual==expected

def prove_source(api,identity,source):
    if source.get('convertResult',-1)<=0 or not source.get('messages'): raise ValueError('未知/隔离来源不得释放')
    base=f"/api/v1/projects/{identity['projectId']}/devices/{identity['deviceId']}"
    model=identity['model']; proof=[]
    for message in source['messages']:
        body=message['body']; kind=message['kind']
        if body['modelVersion']!=model['versionNumber']: raise ValueError('来源与绑定模型版本不同')
        if kind:
            actual=api.request(base+'/events/'+body['messageId'])
            if (actual['messageId']!=body['messageId'] or actual['eventKey']!=EVENTS[kind] or
                not equal(actual['params'],body['params']) or actual['occurredAt']!=body['occurredAt'] or
                actual['modelVersion']!=body['modelVersion'] or actual['thingModelVersionId']!=model['id'] or
                actual['eligibility']!='CURRENT' or actual['level']!=('INFO' if kind<3 else 'WARNING') or
                actual['params'].get('sourceRecordId')!=source['sourceRecordId']):
                raise ValueError('事件业务证据不一致')
            proof.append(dict(kind='event-exact-message-id',messageId=body['messageId']))
        else:
            until=(datetime.fromisoformat(body['occurredAt'].replace('Z','+00:00'))+timedelta(seconds=1)).isoformat().replace('+00:00','Z')
            window={'from':body['occurredAt'],'to':until}
            logs=api.request(base+'/messages?'+urllib.parse.urlencode(dict(window,direction='UP',messageType='PROPERTY_REPORT',limit=200)))
            if logs['nextCursor'] is not None or logs.get('hasMore'):raise ValueError('属性消息窗口不完整')
            messages=logs['items'];ids=[row['messageId'] for row in messages]
            if len(ids)!=len(set(ids)) or ids.count(body['messageId'])!=1:raise ValueError('属性精确消息ID缺失或重复')
            payloads=[]
            for row in messages:
                if (row['deviceId']!=identity['deviceId'] or row['protocol']!='MQTT' or row['direction']!='UP' or
                    row['messageType']!='PROPERTY_REPORT' or row['ts']!=body['occurredAt'] or not row['processedAt'] or
                    row['errorCode'] is not None or row['truncated'] or row['sampled']):raise ValueError('属性处理日志证据不完整')
                payload=json.loads(row['payloadSummary'])
                if not isinstance(payload,dict):raise ValueError('属性日志正文无效')
                payloads.append(payload)
                if row['messageId']==body['messageId'] and not equal(payload,body['payload']):raise ValueError('属性消息正文不匹配')
            for key,value in body['payload'].items():
                query=urllib.parse.urlencode(dict(window,propertyKey=key,limit=500))
                history=api.request(base+'/telemetry/property?'+query)
                if history['nextCursor'] is not None: raise ValueError('属性窗口不完整')
                remaining=[p[key] for p in payloads if key in p]
                for row in history['items']:
                    indexes=[i for i,v in enumerate(remaining) if equal(v,row['value']) and row['dataType']==('SWITCH' if type(v) is bool else 'NUMBER')]
                    if (row['ts']!=body['occurredAt'] or row['modelVersion']!=body['modelVersion'] or
                        row['thingModelVersionId']!=model['id'] or not indexes):raise ValueError('属性业务语义存在歧义')
                    remaining.pop(indexes[0])
                if remaining:raise ValueError('属性历史缺失，处理日志不能替代历史')
                proof.append(dict(kind='property-exact-processed-message-and-complete-history-window',messageId=body['messageId'],propertyKey=key,occurredAt=body['occurredAt'],windowPointCount=len(history['items'])))
    return dict(sourceRecordId=source['sourceRecordId'],proof=proof,
                propertyMessageIdVerified=any(m['kind']==0 for m in source['messages']),propertyHistoryRowMessageIdVerified=False,allBusinessFactsPresent=True)
