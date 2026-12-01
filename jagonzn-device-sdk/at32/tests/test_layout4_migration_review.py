"""布局迁移只读审查；合成来源，禁止通过快照宣称实板可擦写。"""
import copy
import struct
import unittest
from layout4_migration_review import review
from native_package import metadata
from test_outbox_migration_review import page, seal


def snapshot():
    image = bytearray(b'\xff'*0x20000)
    boot = b'B'*8192
    app = struct.pack('<2I',0x20004000,0x08002009)+b'A'*100
    image[:8192] = boot
    image[0x2000:0x2000+len(app)] = app
    image[0x1e800:0x1ec00] = metadata(app,b'',boot,3)
    for start in (0x16000,0x16800,0x1f000):
        image[start:start+1024] = page(4,1)
        image[start+1024:start+2048] = page(4,2)
    return bytes(image)


class Cases(unittest.TestCase):
    def test_exact_bank_bytes_and_no_false_qualification(self):
        source = snapshot(); pages, result = review(source,source)
        self.assertEqual(pages,tuple(source[i:i+1024] for i in (0x16000,0x16400,0x16800,0x16c00)))
        self.assertEqual([x['targetOffset'] for x in result['pages']],[0x19800,0x19c00,0x1a000,0x1a400])
        self.assertEqual((result['mainCount'],result['archiveCount'],result['overflowCount']),(1,1,1))
        for key in ('currentPhysicalStateVerified','executable','flashExecuted','recoveryQualified'):
            self.assertFalse(result[key])

    def test_mismatched_or_changed_source_and_nonempty_destination_rejected(self):
        source=snapshot()
        with self.assertRaises(ValueError): review(source,source[:-1])
        for offset in (0,0x2008,0x19800):
            bad=bytearray(source);bad[offset]^=1
            with self.subTest(offset=offset), self.assertRaises(ValueError): review(bytes(bad),bytes(bad))

    def test_bad_or_ambiguous_bank_and_foreign_identity_rejected(self):
        source=bytearray(snapshot())
        for mode in ('bad','ambiguous','foreign','foreign_inactive'):
            s=copy.copy(source)
            if mode=='bad':
                s[0x16000:0x16800]=bytes(2048)
            elif mode=='ambiguous':
                s[0x16400:0x16800]=page(4,1)
            elif mode=='foreign':
                for start in (0x16000,0x16400):
                    p=bytearray(s[start:start+1024]);p[944]^=1;s[start:start+1024]=seal(p)
            else:
                p=bytearray(s[0x16000:0x16400]);p[944]^=1;s[0x16000:0x16400]=seal(p)
            with self.subTest(mode=mode), self.assertRaises(ValueError): review(bytes(s),bytes(s))

    def test_damaged_inactive_page_is_copied_not_repaired(self):
        source=bytearray(snapshot());source[0x16000+1020]^=1
        pages,result=review(bytes(source),bytes(source))
        self.assertEqual(pages[0],source[0x16000:0x16400])
        self.assertFalse(result['pages'][0]['valid'])
        self.assertTrue(result['pages'][1]['active'])


if __name__=='__main__': unittest.main()
