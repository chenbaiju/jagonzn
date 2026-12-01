"""JG-M01本机辅助恢复：仅为固定实验候选重新置备RAM，不保存设备秘密到Flash。"""
from __future__ import annotations
import argparse
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import time
import uuid

READY = 0x544C4331
CONFIG = 0x20000110
PHASE = 0x20000004
PIN = "831fac35bb3d245be3ad13eb0b66dfad150b84fafcd3d1bdbda87ef27661f57a"
PROFILES = {
    "07": (49096, PIN, CONFIG),
    "09": (52456, "788dc1ca13362c4d4a34c9896f62698d1a642f39afd9369f40310b5a02cf9974", 0x20000128),
}
BASE = ["exec DisableAutoUpdateFW", "exec InhibitConnectRetries=1",
        "exec ForceAttachTarget=1", "device Cortex-M4", "si SWD", "speed 1000",
        "connect", "WriteDP 2 0", "WriteDP 1 0x50000000",
        "exec SetAllowStopMode=0", "exec InvalidateCache"]


def config_blob(identity, credential, anchor, address, port, utc, entropy):
    if (identity["deviceId"] != credential["deviceId"] or
            identity["credentialId"] != credential["id"]):
        raise ValueError("设备与凭据不匹配")
    ip = ipaddress.IPv4Address(address)
    if not ip.is_private or ip.is_unspecified or not 1 <= port <= 65535:
        raise ValueError("台架地址无效")
    if not 1704067200 <= utc <= 4102444799 or len(entropy) != 32 or not any(entropy):
        raise ValueError("时间或种子无效")
    dn, point = bytes.fromhex(anchor["dn"]), bytes.fromhex(anchor["point"])
    if not 0 < len(dn) <= 256 or len(point) != 65 or point[0] != 4:
        raise ValueError("信任锚无效")
    token = credential["plainSecret"]
    if not re.fullmatch(r"[0-9a-fA-F]{64}", token):
        raise ValueError("设备凭据格式无效")
    result = bytearray(700)
    struct.pack_into("<III4sHH", result, 0, 0, 1, utc, ip.packed, port, len(dn))
    for offset, value in [(20, anchor["hostname"]), (85, identity["projectKey"]),
                          (150, identity["deviceKey"]), (215, identity["clientId"]),
                          (280, token)]:
        encoded = value.encode("ascii")
        if not 0 < len(encoded) <= 64 or b"\0" in encoded:
            raise ValueError("配置字段长度无效")
        result[offset:offset + len(encoded)] = encoded
    result[345:377] = entropy
    result[377:377 + len(dn)] = dn
    result[633:698] = point
    return result


def read_word(output, address):
    match = re.search(rf"(?m)^{address:08X}\s*=\s*([0-9A-F]{{8}})\b", output, re.I)
    if not match:
        raise ValueError("缺少状态读取结果")
    return int(match[1], 16)


def candidate_profile(image, candidate="07"):
    """仅选择已烧录审查过的候选，RAM地址不能由外部参数指定。"""
    if candidate not in PROFILES:
        raise ValueError("未知候选")
    profile = PROFILES[candidate]
    if len(image) != profile[0] or hashlib.sha256(image).hexdigest() != profile[1]:
        raise ValueError("候选长度或摘要不匹配")
    return profile


def needs_restore(output, config=CONFIG):
    return (read_word(output, PHASE) == 1 and read_word(output, config) == 0
            and "CPU is not halted." in output)


def restore_history(path, utc, monotonic):
    """重启辅助程序也保留一小时恢复次数，不通过重启绕过上限。"""
    if not path.exists():
        return []
    result = []
    for line in path.read_text(encoding="utf-8").splitlines():
        record = json.loads(line)
        if record.get("event") == "ram_restored":
            at = datetime.fromisoformat(record["at"])
            if at.tzinfo is None:
                raise ValueError("恢复历史缺少时区")
            age = utc - at.timestamp()
            if age < 3600:
                result.append(monotonic - age)
    return result


def transport_present(output, local_ip, port, device_ip):
    """活动传输期间不触碰探针；TCP存在不作为MQTT入库成功证据。"""
    local_ip = str(ipaddress.IPv4Address(local_ip))
    device_ip = str(ipaddress.IPv4Address(device_ip))
    for line in output.splitlines():
        fields = line.split()
        if (len(fields) >= 4 and fields[0] == "TCP" and
                fields[1] == f"{local_ip}:{port}" and
                fields[2].rsplit(":", 1)[0] == device_ip and fields[3] == "ESTABLISHED"):
            return True
    return False


def decrypt(path):
    class Blob(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("data", ctypes.POINTER(ctypes.c_ubyte))]
    buffer = ctypes.create_string_buffer(path.read_bytes())
    source = Blob(len(buffer) - 1, ctypes.cast(buffer, ctypes.POINTER(ctypes.c_ubyte)))
    target = Blob()
    dll = ctypes.WinDLL("crypt32", use_last_error=True)
    dll.CryptUnprotectData.argtypes = [ctypes.POINTER(Blob), ctypes.c_void_p,
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD,
        ctypes.POINTER(Blob)]
    if not dll.CryptUnprotectData(ctypes.byref(source), None, None, None, None, 1,
                                  ctypes.byref(target)):
        raise ValueError("DPAPI解密失败")
    try:
        return json.loads(ctypes.string_at(target.data, target.size))
    finally:
        kernel = ctypes.WinDLL("kernel32")
        kernel.LocalFree.argtypes = [ctypes.c_void_p]
        kernel.LocalFree(target.data)


class Recovery:
    def __init__(self, args):
        self.args = args
        self.profile = candidate_profile(args.binary.read_bytes(), getattr(args, "candidate", "07"))
        self.root = args.state_dir.resolve()
        self.root.mkdir(parents=True, exist_ok=True)
        self.workspace = self.root / ("private-" + uuid.uuid4().hex)
        self.workspace.mkdir()
        sid = subprocess.run(["whoami", "/user", "/fo", "csv", "/nh"],
                             capture_output=True, check=True).stdout.decode(errors="replace")
        sid = re.search(r"S-1-[0-9-]+", sid).group()
        subprocess.run(["icacls", str(self.workspace), "/inheritance:r", "/grant:r",
                        f"*{sid}:(OI)(CI)F"], capture_output=True, check=True)
        # 同一状态目录仅允许一个恢复进程，防止重复连接和重复置备。
        import msvcrt
        self.lock = (self.root / "recovery.lock").open("a+b")
        self.lock.seek(0); self.lock.write(b"0"); self.lock.flush(); self.lock.seek(0)
        msvcrt.locking(self.lock.fileno(), msvcrt.LK_NBLCK, 1)
        self.restores = restore_history(self.root / "events.jsonl", time.time(), time.monotonic())

    def event(self, event, **fields):
        record = {"at": datetime.now(timezone.utc).isoformat(), "event": event, **fields}
        with (self.root / "events.jsonl").open("a", encoding="utf-8") as out:
            out.write(json.dumps(record, ensure_ascii=False) + "\n")
        (self.root / "status.json").write_text(json.dumps(record, ensure_ascii=False), encoding="utf-8")
        print(json.dumps(record, ensure_ascii=False), flush=True)

    def call(self, commands):
        command_file = self.workspace / "commands.jlink"
        # Commander选择探针使用32位无符号序号；输出仍按原带符号序号核验。
        selection = [BASE[0], "USB " + str(int(self.args.probe_serial) & 0xffffffff), *BASE[1:]]
        command_file.write_text("\n".join(selection + commands + ["exit"]) + "\n", encoding="utf-8")
        try:
            run = subprocess.run([str(self.args.jlink), "-AutoConnect", "0", "-NoGui", "0",
                "-ExitOnError", "1", "-CommandFile", str(command_file)],
                capture_output=True, timeout=15)
            output = run.stdout.decode("utf-8", errors="replace")
            if (run.returncode or "Could not" in output or "ERROR:" in output or
                    f"S/N: {self.args.probe_serial}" not in output):
                raise RuntimeError("探针调用或身份核验失败")
            voltage = re.search(r"VTref=([0-9.]+)V", output)
            if not voltage or not 2.8 <= float(voltage[1]) <= 3.6:
                raise RuntimeError("目标电压无效")
            return output
        finally:
            command_file.unlink(missing_ok=True)

    def verify_firmware(self):
        image = self.args.binary.read_bytes()
        self.profile = candidate_profile(image, getattr(self.args, "candidate", "07"))
        readback = self.workspace / "application.bin"
        try:
            self.call([f'SaveBin "{readback}" 0x08002000 0x{len(image):X}'])
            if hashlib.sha256(readback.read_bytes()).hexdigest() != self.profile[1]:
                raise ValueError("实物应用与指定候选不匹配")
        finally:
            readback.unlink(missing_ok=True)

    def restore(self):
        now = time.monotonic()
        self.restores = [at for at in self.restores if now - at < 3600]
        if len(self.restores) >= 3:
            raise RuntimeError("一小时内三次恢复上限，停止重复置备")
        self.verify_firmware()
        credential = decrypt(self.args.credential)
        blob = config_blob(json.loads(self.args.identity.read_text(encoding="utf-8")),
            credential, json.loads(self.args.anchor.read_text(encoding="utf-8")),
            self.args.broker_ip, self.args.port, int(time.time()), os.urandom(32))
        credential.clear()
        path = self.workspace / "ram.bin"
        try:
            with path.open("xb") as out:
                out.write(blob)
            blob[:] = bytes(700)
            # 已确认处于等待配置状态；仅暂停写RAM，ready最后写入，再运行。
            try:
                self.call(["exec SetAllowStopMode=1", "h",
                    f'loadfile "{path}" 0x{self.profile[2]:08X} noreset',
                    f"w4 0x{self.profile[2]:08X} 0x{READY:08X}", "g"])
            except (RuntimeError, OSError, subprocess.SubprocessError):
                # 命令失败可能发生在暂停之后，尽力恢复CPU运行，不能把失败记作已置备。
                try:
                    self.call(["g"])
                except (RuntimeError, OSError, subprocess.SubprocessError):
                    self.event("resume_failed")
                raise
            self.restores.append(now)
            self.event("ram_restored", freshUtc=True, freshEntropy=True, flashWritten=False)
        finally:
            blob[:] = bytes(700)
            path.unlink(missing_ok=True)

    def run(self):
        try:
            self.event("candidate_file_verified", firmwareSha256=self.profile[1],
                       candidate=getattr(self.args, "candidate", "07"), pid=os.getpid())
            verified = False
            if self.args.exercise_reset:
                self.verify_firmware()
                verified = True
                self.call(["exec SetAllowStopMode=1", "r", "g"])
                self.event("test_reset", flashWritten=False)
                time.sleep(2)
            failures = 0
            while True:
                stop = self.root / "stop.request"
                if stop.exists():
                    stop.unlink()
                    self.event("stopped")
                    return
                try:
                    connections = subprocess.run(["netstat", "-an", "-p", "tcp"],
                        capture_output=True, check=True, timeout=5).stdout.decode(errors="replace")
                    if transport_present(connections, self.args.broker_ip,
                                         self.args.port, self.args.device_ip):
                        self.event("transport_present", probeSkipped=True)
                        failures = 0
                        time.sleep(self.args.interval)
                        continue
                    if not verified:
                        self.verify_firmware()
                        self.event("candidate_verified", firmwareSha256=self.profile[1])
                        verified = True
                    output = self.call([f"mem32 0x{PHASE:08X} 1",
                                        f"mem32 0x{self.profile[2]:08X} 1", "ih"])
                    if needs_restore(output, self.profile[2]):
                        self.restore()
                    else:
                        self.event("observed", phase=read_word(output, PHASE),
                                   ready=read_word(output, self.profile[2]) == READY)
                    failures = 0
                except (RuntimeError, ValueError, OSError, subprocess.SubprocessError) as error:
                    failures += 1
                    self.event("failed", category=type(error).__name__, consecutive=failures)
                    if failures >= 3:
                        raise RuntimeError("连续三次失败，停止恢复") from None
                time.sleep(self.args.interval)
        finally:
            self.lock.close()
            # 只清理本进程创建的文件，不递归删除其他日志或缓存。
            for name in ("commands.jlink", "application.bin", "ram.bin"):
                (self.workspace / name).unlink(missing_ok=True)
            self.workspace.rmdir()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("jlink", "binary", "credential", "identity", "anchor", "state-dir"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--probe-serial", required=True)
    parser.add_argument("--candidate", choices=tuple(PROFILES), default="07",
                        help="显式选择已审查候选；默认为07，09使用独立RAM地址")
    parser.add_argument("--broker-ip", required=True)
    parser.add_argument("--device-ip", required=True)
    parser.add_argument("--port", type=int, default=18883)
    parser.add_argument("--interval", type=int, default=15)
    parser.add_argument("--exercise-reset", action="store_true",
                        help="明确执行一次受控复位后继续监测；普通启动不复位")
    args = parser.parse_args()
    if os.name != "nt" or args.interval < 10:
        parser.exit(2, "仅支持Windows台架，读取间隔至少10秒。\n")
    try:
        Recovery(args).run()
    except (RuntimeError, ValueError, OSError, subprocess.SubprocessError):
        parser.exit(2, "恢复程序停止；检查本机回执、原配接线及服务。\n")
