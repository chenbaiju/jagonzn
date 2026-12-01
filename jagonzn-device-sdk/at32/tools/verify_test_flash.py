"""核验台架试写后的应用及其余主Flash；只读取文件，不连接设备。"""
import argparse
import hashlib
import json
from pathlib import Path

def verify(before, after, application):
    if len(before) != 0x20000 or len(after) != 0x20000:
        raise ValueError("前后主Flash读回均须完整128KB")
    if not 8 <= len(application) <= 0xD800:
        raise ValueError("应用必须位于原54KB限额内")
    initial_sp = int.from_bytes(application[:4], "little")
    reset = int.from_bytes(application[4:8], "little")
    if not 0x20000000 < initial_sp <= 0x20008000 or initial_sp % 8 or not reset & 1 or not 0x08002000 <= (reset & ~1) < 0x08002000 + len(application):
        raise ValueError("应用向量不符合目标RAM/应用范围")
    if after[0x2000:0x2000+len(application)] != application:
        raise ValueError("试写应用与当前候选逐字节不一致")
    ranges = [("bootloader", 0, 0x2000), ("record", 0xF800, 0xFC00),
              ("configuration", 0xFC00, 0x10000), ("upgrade-cache", 0x10000, 0x1D800),
              ("tail", 0x1D800, 0x20000)]
    unchanged = {}
    for name, start, end in ranges:
        unchanged[name] = before[start:end] == after[start:end]
    if not all(unchanged.values()):
        raise ValueError("应用之外主Flash发生变化：" + ", ".join(name for name, same in unchanged.items() if not same))
    return {"applicationIdentical": True, "applicationBytes": len(application),
            "applicationSha256": hashlib.sha256(application).hexdigest(), "outsideApplicationUnchanged": unchanged,
            "beforeSha256": hashlib.sha256(before).hexdigest(), "afterSha256": hashlib.sha256(after).hexdigest(),
            "scope": "main-flash-only; not restore-exercise, other-board backup or platform qualification"}

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["before", "after", "application", "report"]:
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    try:
        receipt = verify(args.before.read_bytes(), args.after.read_bytes(), args.application.read_bytes())
        with args.report.open("x", encoding="utf-8") as stream:
            json.dump(receipt, stream, indent=2); stream.write("\n")
        print("应用逐字节一致，Bootloader/记录/配置/升级缓存/尾部均未变；不等于恢复演练")
    except (OSError, ValueError) as error:
        parser.exit(2, str(error) + "\n")
