import hashlib
import unittest
from unittest.mock import patch
from layout4_protected_update import validate_materials


class Tests(unittest.TestCase):
    def setUp(self):
        self.old=bytearray(b'\xff'*0x20000);self.new=bytearray(self.old)
        for start,end in ((40,72),(72,104),(234,250)):
            self.old[0x1d000+start:0x1d000+end]=b'a'*(end-start)
            self.new[0x1d000+start:0x1d000+end]=b'b'*(end-start)

    def check(self,old,new,old_password=123,new_password=456,**options):
        return validate_materials(bytes(old),bytes(new),hashlib.sha256(old).hexdigest(),
                                  hashlib.sha256(new).hexdigest(),old_password,new_password,**options)

    @staticmethod
    def config(ip,project=b'project',device=b'device'):
        wire=bytearray(768);wire[:8]=b'TLCF\x02\x00\x00\x03'
        wire[81:81+len(project)]=project;wire[146:146+len(device)]=device
        wire[374:378]=bytes(ip);return bytes(wire)

    def test_fresh_materials_and_same_configuration_accepted(self):
        with patch('layout4_protected_update._open_config',return_value=b'same configuration'):
            self.check(self.old,self.new)

    def test_key_identity_password_or_counter_reuse_rejected(self):
        for kind in ('key','seed','nonce','identity','counter','password'):
            new=bytearray(self.new)
            if kind in ('key','seed','nonce'):
                start,end={'key':(40,72),'seed':(72,104),'nonce':(234,250)}[kind]
                new[0x1d000+start:0x1d000+end]=self.old[0x1d000+start:0x1d000+end]
            if kind=='identity':new[0x1d008]^=1
            if kind=='counter':new[0x18800]=0
            with self.subTest(kind=kind),patch('layout4_protected_update._open_config',return_value=b'same'),self.assertRaises(ValueError):
                self.check(self.old,new,new_password=123 if kind=='password' else 456)

    def test_configuration_change_rejected(self):
        with patch('layout4_protected_update._open_config',side_effect=(b'old',b'changed')),self.assertRaises(ValueError):
            self.check(self.old,self.new)

    def test_declared_command_journal_clear_is_bounded(self):
        old=bytearray(self.old);old[0x1f800:0x20000]=b'J'*0x800
        target=bytearray(self.new);target[0x1f800:0x20000]=b'\xff'*0x800
        source=hashlib.sha256(old[0x1f800:0x20000]).hexdigest()
        cleared=hashlib.sha256(b'\xff'*0x800).hexdigest()
        with patch('layout4_protected_update._open_config',return_value=b'same'):
            self.check(old,target,command_journal_cleared=True,
                       source_journal_sha=source,target_journal_sha=cleared)
        bad=bytearray(target);bad[0x1f800]=0
        with patch('layout4_protected_update._open_config',return_value=b'same'),self.assertRaises(ValueError):
            self.check(old,bad,command_journal_cleared=True,
                       source_journal_sha=source,target_journal_sha=cleared)
        # 已安装目标本身已清空日志时，允许第二次清日志重建。
        with patch('layout4_protected_update._open_config',return_value=b'same'):
            self.check(self.old,target,command_journal_cleared=True,
                       source_journal_sha='a'*64,target_journal_sha=cleared)

    def test_reviewed_broker_ip_change_only(self):
        endpoint={'fields':['ip'],'oldIp':'192.168.1.99','newIp':'192.168.1.128'}
        old_wire=self.config([192,168,1,99]);new_wire=self.config([192,168,1,128])
        with patch('layout4_protected_update._open_config',side_effect=(old_wire,new_wire)):
            self.check(self.old,self.new,allow_endpoint_change=True,endpoint=endpoint)
        with patch('layout4_protected_update._open_config',side_effect=(old_wire,new_wire)),self.assertRaises(ValueError):
            self.check(self.old,self.new,allow_endpoint_change=False,endpoint=endpoint)
        other=self.config([192,168,1,128],project=b'other')
        with patch('layout4_protected_update._open_config',side_effect=(old_wire,other)),self.assertRaises(ValueError):
            self.check(self.old,self.new,allow_endpoint_change=True,endpoint=endpoint)
        wrong={'fields':['ip'],'oldIp':'192.168.1.99','newIp':'192.168.1.129'}
        with patch('layout4_protected_update._open_config',side_effect=(old_wire,new_wire)),self.assertRaises(ValueError):
            self.check(self.old,self.new,allow_endpoint_change=True,endpoint=wrong)


if __name__=='__main__':unittest.main()
