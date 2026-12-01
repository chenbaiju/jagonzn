"""PB3逻辑电平消抖的实际C宿主向量；不读取硬件或触发复位/锁控。"""
import argparse
import json
from pathlib import Path
import subprocess
import unittest
from platform_uplink_cases import SDK, digest, linux_path


class Cases(unittest.TestCase):
    def test_verified_high_closed_contact_near_separated_near(self):
        samples = [(t, 1) for t in range(0, 5001, 5)]
        samples += [(t, 0) for t in range(5005, 10006, 5)]
        samples += [(t, 1) for t in range(10010, 15011, 5)]
        rows = self.run_samples(1, samples)
        self.assertEqual([row["doorOpen"] for row in rows if row["result"] == 1], [0, 1, 0])
        self.assertEqual(rows[-1], {"result": 0, "known": 1, "doorOpen": 0})

    def run_commands(self, commands):
        result = subprocess.run(["wsl","--exec",linux_path(EXECUTABLE)],input="\n".join(commands)+"\n",capture_output=True,
                                text=True,encoding="utf-8",errors="replace",timeout=10)
        self.assertEqual(result.returncode,0,result.stderr)
        return [json.loads(line) for line in result.stdout.splitlines()]

    def test_interrupt_samples_continue_during_blocked_network_reader(self):
        # 模拟主循环阻塞191ms；ISR独立采样，命令读取不重置已稳定状态。
        commands=["init 0"]+[f"sample {t} 0" for t in range(1192)]+["read 1191"]
        rows=self.run_commands(commands)
        self.assertEqual(rows[-1],{"result":0,"known":1,"doorOpen":0})
        # 中断本身停采时，过期快照仍必须拒绝；读取不会回写采样状态。
        rows=self.run_commands(commands+["read 1211","read 1212","sample 1212 0","read 1212"])
        self.assertEqual([r["known"] for r in rows[-4:]], [1,0,0,0])

    def test_snapshot_freshness_across_tick_wrap_and_full_recovery(self):
        start=0xfffffc18
        commands=["init 1"]+[f"sample {(start+t)&0xffffffff} 0" for t in range(1001)]
        rows=self.run_commands(commands+["read 20","read 21"])
        self.assertEqual(rows[-2],{"result":0,"known":1,"doorOpen":1})
        self.assertEqual(rows[-1]["known"],0)

    def run_samples(self, polarity, samples):
        data = f"init {polarity}\n"+"".join(f"sample {t & 0xffffffff} {v}\n" for t,v in samples)
        result = subprocess.run(["wsl","--exec",linux_path(EXECUTABLE)],input=data,capture_output=True,
                                text=True,encoding="utf-8",errors="replace",timeout=10)
        self.assertEqual(result.returncode,0,result.stderr)
        return [json.loads(line) for line in result.stdout.splitlines()]

    def test_both_polarities_and_initial_unknown(self):
        for closed in (0,1):
            rows = self.run_samples(closed, [(t,closed) for t in range(0,1001,5)])
            self.assertTrue(all(not r["known"] for r in rows[:-1]))
            self.assertEqual(rows[-1],{"result":1,"known":1,"doorOpen":0})
            rows = self.run_samples(closed, [(t,1-closed) for t in range(0,1001,5)])
            self.assertEqual(rows[-1],{"result":1,"known":1,"doorOpen":1})

    def test_chatter_is_not_counted_as_stable_time(self):
        samples = [(t,(t//5)%2) for t in range(0,2000,5)]
        rows = self.run_samples(0,samples)
        self.assertTrue(all(not r["known"] for r in rows))

    def test_transition_preserves_last_debounced_state_until_stable(self):
        rows = self.run_samples(0,[(t,0) for t in range(0,1001,5)]+[(t,1) for t in range(1005,2006,5)])
        self.assertTrue(all(r["doorOpen"]==0 for r in rows[:402]))
        self.assertEqual(rows[-1],{"result":1,"known":1,"doorOpen":1})
        self.assertEqual(sum(r["result"]==1 for r in rows),2)

    def test_gap_cancels_known_and_requires_new_full_window(self):
        rows = self.run_samples(0,[(t,0) for t in range(0,1001,5)]+[(t,0) for t in range(1021,2022,5)])
        self.assertEqual(rows[202],{"result":0,"known":0,"doorOpen":0})
        self.assertTrue(all(not r["known"] for r in rows[202:-1]))
        self.assertEqual(rows[-1]["known"],1)

    def test_tick_wrap_and_jitter_are_elapsed_time(self):
        base=0xfffffe00
        rows=self.run_samples(0,[(base+t,1) for t in range(0,1001,10)])
        self.assertEqual(rows[-1],{"result":1,"known":1,"doorOpen":1})
        rows=self.run_samples(1,[(t,0) for t in range(0,1001,20)])
        self.assertEqual(rows[-1]["known"],1)

    def test_invalid_sample_invalidates_prior_confidence(self):
        rows=self.run_samples(0,[(t,0) for t in range(0,1001,5)]+[(1005,2),(1010,0)])
        self.assertEqual(rows[-2],{"result":-1,"known":0,"doorOpen":0})
        self.assertEqual(rows[-1]["known"],0)
        self.assertEqual(self.run_samples(2,[])[0]["result"],-1)


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__); parser.add_argument("--output",type=Path,required=True)
    args=parser.parse_args(); args.output.mkdir(parents=True,exist_ok=False)
    EXECUTABLE=args.output/"door_host"
    sources=[SDK/"src/jagonzn_door.c",SDK/"tests/door_host.c"]
    command=["wsl","--exec","gcc","-std=c99","-Wall","-Wextra","-Werror","-O1",
        "-fsanitize=address,undefined","-no-pie","-I"+linux_path(SDK/"src"),
        *(linux_path(p) for p in sources),"-o",linux_path(EXECUTABLE)]
    compiled=subprocess.run(command,capture_output=True,text=True,encoding="utf-8",errors="replace",timeout=30)
    (args.output/"compile.log").write_text(compiled.stdout+compiled.stderr,encoding="utf-8")
    if compiled.returncode: raise SystemExit("消抖编译失败")
    result=unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(Cases))
    (args.output/"door-receipt.json").write_text(json.dumps({"passed":result.wasSuccessful(),
        "tests":result.testsRun,"hardwareExecuted":False,"sourceSha256":{str(p):digest(p) for p in
        [*sources,SDK/"src/jagonzn_door.h",Path(__file__)]}},indent=2)+"\n")
    raise SystemExit(0 if result.wasSuccessful() else 1)
