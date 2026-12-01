import sys,unittest,tempfile
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from native_uart_feedback import feedback,ring_delta,map_symbols,capture

def packet(command,payload=b'',direction=1):
    x=bytes([85,170,direction,command])+len(payload).to_bytes(2,'little')+payload
    return x+bytes([sum(x)&255])

class Cases(unittest.TestCase):
    def test_all_commands_and_directions_visible_without_payload(self):
        r=feedback(packet(2,b'\x00')+packet(0xa2,b'\x00')+packet(7,b'secret',2))
        self.assertEqual([x['command'] for x in r['feedbackFrames']],[2,162,7])
        self.assertNotIn('secret',str(r));self.assertFalse(r['automaticSuccessInferred'])
        self.assertEqual(r['feedbackFrames'][1]['replyByte'],0)
        self.assertNotIn('replyByte',r['feedbackFrames'][0])
    def test_heartbeat_does_not_starve_response_metadata(self):
        r=feedback(packet(1,bytes(22))*100+packet(10,b'\0'))
        self.assertEqual(r['heartbeatFrames'],100);self.assertEqual(r['feedbackFrames'][0]['command'],10)
    def test_invalid_checksum_not_accepted(self):
        r=feedback(packet(0xa2,b'\0')[:-1]+b'\xff');self.assertEqual(r['invalidFrames'],1)
        self.assertNotIn('replyByte',r['feedbackFrames'][0])
    def test_nested_headers_do_not_become_response(self):
        r=feedback(packet(4,packet(0xa2,b'\0')));self.assertEqual(len(r['feedbackFrames']),1)
    def test_partial_and_bounds(self):
        self.assertTrue(feedback(packet(4,b'hello')[:-1])['partialFrame'])
        with self.assertRaises(ValueError):feedback(b'x'*65537)
        r=feedback(packet(4)*70);self.assertEqual(len(r['feedbackFrames']),64);self.assertEqual(r['observationsDropped'],6)
    def test_ring_wrap(self):
        ring=bytes(range(256));self.assertEqual(ring_delta(254,2,ring),bytes([254,255,0,1]))
        self.assertEqual(ring_delta(2,2,ring),b'')
        with self.assertRaises(ValueError):ring_delta(0,256,ring)
    def test_capture_failure_still_saves_partial_evidence(self):
        import json
        class Broken:
            def read32(self,address):return 0
            def read(self,address,size):raise RuntimeError('test disconnect')
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaises(RuntimeError):
                capture(Broken(),{'lock_head':1,'lock_rx':2,'tl_port_uart_overruns':3},folder,1)
            report=json.loads((Path(folder)/'feedback.json').read_text(encoding='utf-8'))
            self.assertEqual(report['errorClass'],'RuntimeError')
            self.assertFalse(report['captureCompletenessProven'])
            self.assertFalse(report['ramWritten'])
            self.assertFalse(report['uartCommandsSent'])
        with self.assertRaises(ValueError):capture(None,{},Path('.'),61)
    def test_candidate_map_validation(self):
        text='lock_head 0x20001000 Data 4 x\nlock_rx 0x20001100 Data 256 x\ntl_port_uart_overruns 0x20001200 Data 8 x\n'
        self.assertEqual(map_symbols(text)['lock_head'],0x20001000)
        with self.assertRaises(ValueError):map_symbols(text.replace('Data 256','Data 255'))
        with self.assertRaises(ValueError):map_symbols(text.replace('0x20001000','0x08001000'))
if __name__=='__main__':unittest.main()
