"""离线分析AT32锁控UART抓取字节；不连接探针，也不执行控制命令。"""
from __future__ import annotations

import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import subprocess

MAX_CAPTURE_BYTES = 65536
MAX_FRAME_PAYLOAD = 280
MAX_OBSERVATIONS = 64


def _validate_observed_at(value: str | None) -> str | None:
    if value is None:
        return None
    try:
        parsed = datetime.fromisoformat(value.replace("Z", "+00:00"))
    except ValueError as error:
        raise ValueError("采集时间必须是带时区的ISO-8601时间") from error
    if parsed.tzinfo is None:
        raise ValueError("采集时间必须带时区，不能用无时区的本机时间")
    return value


def analyze_capture(data: bytes, *, capture_tick: int | None = None,
                    observed_at: str | None = None, limit: int = 32) -> dict:
    """只输出帧头、校验和心跳Path/Sta状态，不保存任意帧负载。"""
    if not isinstance(data, bytes):
        raise ValueError("抓取内容必须是字节串")
    if len(data) > MAX_CAPTURE_BYTES:
        raise ValueError("抓取超过64KB上限")
    if capture_tick is not None and (type(capture_tick) is not int or not 0 <= capture_tick <= 0xFFFFFFFF):
        raise ValueError("采集tick必须是uint32")
    observed_at = _validate_observed_at(observed_at)
    if type(limit) is not int or not 1 <= limit <= MAX_OBSERVATIONS:
        raise ValueError("诊断记录上限必须在1到64之间")

    rows = []
    frames = checksum_failures = unknown_commands = unknown_states = 0
    observation_candidates = 0
    malformed_headers = 0
    partial_header = partial_frame = False
    cursor = 0

    while cursor < len(data):
        start = data.find(b"\x55\xaa", cursor)
        if start < 0:
            break
        if len(data) - start < 6:
            partial_header = True
            break
        direction, command = data[start + 2], data[start + 3]
        length = int.from_bytes(data[start + 4:start + 6], "little")
        if length > MAX_FRAME_PAYLOAD:
            malformed_headers += 1
            cursor = start + 1
            continue
        end = start + 7 + length
        if end > len(data):
            partial_frame = True
            break

        frames += 1
        packet = data[start:end]
        expected = sum(packet[:-1]) & 0xFF
        checksum = packet[-1]
        valid_checksum = checksum == expected
        payload = packet[6:-1]
        row = None

        if not valid_checksum:
            checksum_failures += 1
            row = dict(kind="checksum_error")
        elif command == 1 and length == 22:
            if direction != 1:
                unknown_commands += 1
                row = dict(kind="unknown_command")
            else:
                ble, path_sta = payload[8], payload[9]
                path, sta = path_sta & 0x0F, path_sta >> 4
                unknown = ble > 1 or sta > 1 or path > 7
                if unknown:
                    unknown_states += 1
                row = dict(kind="unknown_state" if unknown else "heartbeat_state",
                           rawState=dict(bleFlag=ble, pathNibble=path, staNibble=sta))
        elif not (direction == 1 and (
                (command == 0xA2 and length == 1) or
                (command == 9 and length == 1) or
                (command == 10 and length <= 1))):
            unknown_commands += 1
            row = dict(kind="unknown_command")

        if row is not None:
            observation_candidates += 1
            row.update(frameOffset=start, direction=direction, command=command, length=length,
                       checksum=checksum, expectedChecksum=expected, checksumValid=valid_checksum,
                       captureTick=capture_tick, observedAt=observed_at)
            if len(rows) < limit:
                rows.append(row)
        cursor = end

    return dict(schema="jagonzn-jg-m01-uart-diagnostic/v1", captureBytes=len(data),
                captureSha256=hashlib.sha256(data).hexdigest(), captureTick=capture_tick,
                observedAt=observed_at, timestampScope="capture_window_not_per_frame",
                framesSeen=frames, checksumFailures=checksum_failures,
                unknownCommands=unknown_commands, unknownStates=unknown_states,
                malformedHeaders=malformed_headers, partialHeader=partial_header,
                partialFrame=partial_frame, observations=rows,
                observationsDropped=max(0, observation_candidates - len(rows)),
                containsRawPayload=False)


def _repository_root(path: Path) -> Path:
    for parent in path.resolve().parents:
        if (parent / ".git").exists():
            return parent
    raise ValueError("无法定位主仓库")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True, help="只读UART原始抓取字节")
    parser.add_argument("--output", type=Path, required=True, help="新建于Git忽略目录的JSON诊断回执")
    parser.add_argument("--capture-tick", type=lambda value: int(value, 0))
    parser.add_argument("--observed-at", help="采集窗口时间，必须显式提供且带时区")
    parser.add_argument("--limit", type=int, default=32)
    args = parser.parse_args()
    output = args.output.resolve()
    root = _repository_root(output)
    ignored = subprocess.run(["git", "-C", str(root), "check-ignore", "-q", "--", str(output)],
                             capture_output=True)
    if output.exists() or ignored.returncode:
        raise ValueError("回执必须是新文件并位于Git忽略目录")
    if not output.parent.is_dir():
        raise ValueError("回执父目录必须已存在")
    with args.input.open("rb") as stream:
        capture = stream.read(MAX_CAPTURE_BYTES + 1)
    report = analyze_capture(capture, capture_tick=args.capture_tick,
                             observed_at=args.observed_at, limit=args.limit)
    output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({key: report[key] for key in (
        "captureBytes", "captureSha256", "framesSeen", "checksumFailures",
        "unknownCommands", "unknownStates", "observationsDropped", "containsRawPayload")},
        ensure_ascii=False))


if __name__ == "__main__":
    try:
        main()
    except (OSError, subprocess.SubprocessError, ValueError) as error:
        raise SystemExit(str(error))
