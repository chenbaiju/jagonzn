"""只读检查v3/v4/v5来源页的模型归属；不连接探针、不生成可执行镜像。"""
import argparse
import hashlib
import json
import re
import struct
import uuid
import zlib
from pathlib import Path

PAGE = 1024
START = 0x1F000


def version_valid(value):
    return (isinstance(value, str) and
            re.fullmatch(r'(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})', value) is not None and
            all(int(part) <= 65535 for part in value.split('.')))


def crc8(raw):
    value = 0
    for byte in raw:
        value ^= byte
        for _ in range(8):
            value = (value >> 1) ^ (0x8C if value & 1 else 0)
    return value


def parse_page(page):
    """损坏页返回None；格式/CRC/来源检查先于模型迁移判断。"""
    if len(page) != PAGE:
        return None
    page = bytes(page)
    word = lambda offset: struct.unpack_from('<I', page, offset)[0]
    fmt, count = word(36), word(8)
    if (word(0) != 0x31514C54 or not word(4) or count > 9 or
            word(12) > 1 or word(20) not in (0, 13, 15) or
            word(24) > 1 or word(28) > 1 or fmt not in (3, 4, 5) or
            word(1016) != zlib.crc32(page[:1016]) or word(1020) != 0x43514C54 or
            (fmt >= 4 and word(976) > 1)):
        return None
    model = page[40:73].split(b'\0', 1)
    if len(model) != 2:
        return None
    try:
        model = model[0].decode('ascii')
    except UnicodeDecodeError:
        return None
    if not version_valid(model):
        return None
    legacy = '.'.join(str(part) for part in struct.unpack_from('<3H', page, 988)) if fmt == 5 else None
    if fmt == 5 and (legacy == model or page[994:1016] != b'\xff' * 22):
        return None
    sources, seen = [], set()
    for index in range(count):
        entry = page[80 + index * 96:176 + index * 96]
        valid, flags, previous, reserved = struct.unpack_from('<4I', entry, 80)
        raw = entry[64:80]
        if (valid > 3 or flags & ~(31 if fmt >= 4 else 15) or
                reserved > (1 if fmt == 5 else 0) or crc8(raw[:15]) != raw[15]):
            return None
        if flags & 16 and (word(976) != 1 or valid or flags & 9 or any(raw[8:15])):
            return None
        ids = []
        for offset in (0, 16, 32, 48):
            binary = entry[offset:offset + 16]
            if binary[6] >> 4 != 7 or binary[8] >> 6 != 2 or binary in seen:
                return None
            seen.add(binary)
            ids.append(str(uuid.UUID(bytes=binary)))
        utc = struct.unpack_from('<I', raw)[0]
        sources.append(dict(sourceRecordId=ids[0], messageIds=ids[1:], rawUtc=utc,
                            flags=flags, previousUtc=previous, valid=valid,
                            modelVersion=legacy if fmt == 5 and reserved == 0 else model,
                            modelSelector=reserved,
                            trustedUtc=1704067200 <= utc <= 4102444799 and not bool(flags & 8),
                            entrySha256=hashlib.sha256(entry).hexdigest(),
                            rawSha256=hashlib.sha256(raw).hexdigest()))
    return dict(format=fmt, generation=word(4), modelVersion=model, count=count,
                identityDigest=page[944:976].hex(), sources=sources,
                legacyModelVersion=legacy,
                tamperSignature=page[976:988].hex() if fmt >= 4 else None)


def active_outbox(first):
    if len(first) != 131072:
        raise ValueError('必须提供128KB备份')
    pages = [parse_page(first[START + i * PAGE:START + (i + 1) * PAGE]) for i in range(2)]
    if not any(pages):
        raise ValueError('没有有效v3/v4/v5来源页；不猜测、不初始化')
    selected = 0 if pages[0] else 1
    if all(pages):
        delta = (pages[1]['generation'] - pages[0]['generation']) & 0xFFFFFFFF
        if delta in (0, 0x80000000):
            raise ValueError('来源页代际歧义')
        selected = 1 if delta < 0x80000000 else 0
    return selected, pages[selected]


def declared_formats(package_review, app_sha):
    """旧回执只按v3能力处理；新增能力必须同时绑定应用和构建回执。"""
    cap = package_review.get('outboxCompatibility')
    if cap is None:
        return [3]
    formats = cap.get('readFormats') if isinstance(cap, dict) else None
    if (not isinstance(formats, list) or not formats or
            any(type(v) is not int or v not in (3, 4, 5) for v in formats) or
            len(set(formats)) != len(formats) or cap.get('applicationSha256') != app_sha or
            cap.get('buildReceiptSha256') != package_review.get('appBuildReceiptSha256') or
            not isinstance(cap.get('sourceSha256'), str) or
            re.fullmatch('[0-9a-f]{64}', cap['sourceSha256']) is None or
            re.fullmatch('[0-9a-f]{64}', str(cap.get('buildReceiptSha256'))) is None):
        raise ValueError('来源格式能力未绑定应用/构建回执')
    return formats


def review(first, second, target_model):
    if len(first) != 131072 or first != second:
        raise ValueError('必须提供一致的128KB双备份')
    if not version_valid(target_model):
        raise ValueError('目标模型版本无效')
    selected, active = active_outbox(first)
    conflict = active['count'] > 0 and active['modelVersion'] != target_model
    change_conflict = (active['count'] > 0 or active['format'] == 5) and active['modelVersion'] != target_model
    return dict(contractVersion='jagonzn-jg-m01-outbox-migration-review/v1',
                sourceFlashSha256=hashlib.sha256(first).hexdigest(), activePage=selected,
                active=active, targetModelVersion=target_model,
                nonemptyModelConflict=conflict,
                modelChangeConflict=change_conflict,
                requiredWork=('third model rejected; explicit slot advancement not implemented' if active['format'] == 5
                              else 'v5 explicit migration plan required') if change_conflict else 'no nonempty model migration',
                firmwareMigrationApiImplemented=True, installedFirmwareQualified=False, migrationExecutable=False,
                sourceConfirmationAuthorized=False, flashExecuted=False,
                rollbackPolicy='v3-only firmware must not read v4/v5; preserve latest sources before any rollback',
                quarantinedSourceIds=[s['sourceRecordId'] for s in active['sources'] if not s['trustedUtc']])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--backup-a', type=Path, required=True)
    parser.add_argument('--backup-b', type=Path, required=True)
    parser.add_argument('--target-model', required=True)
    args = parser.parse_args()
    print(json.dumps(review(args.backup_a.read_bytes(), args.backup_b.read_bytes(), args.target_model),
                     ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
