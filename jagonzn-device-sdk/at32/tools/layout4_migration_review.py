"""布局3到布局4的只读记录迁移审查，不生成Flash镜像或执行硬件操作。

输入必须由调用方判断是否为当前设备的可信快照；本模块不声称读回新鲜、允许擦除或可安装。
"""
import hashlib
from outbox_migration_review import parse_page, active_outbox
from native_pc_upgrade import read_metadata

PAGE = 1024
OLD_BANKS = (0x16000, 0x16800)
NEW_BANKS = (0x19800, 0x1a000)


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _bank(source, start):
    pages = [parse_page(source[start+i*PAGE:start+(i+1)*PAGE]) for i in range(2)]
    if not any(pages):
        raise ValueError('记录银行没有有效页，禁止猜测或初始化')
    selected = 0 if pages[0] else 1
    if all(pages):
        delta = (pages[1]['generation']-pages[0]['generation']) & 0xffffffff
        if delta in (0, 0x80000000):
            raise ValueError('记录银行代际歧义')
        selected = 1 if delta < 0x80000000 else 0
    return selected, pages[selected]


def review(source, second):
    """校验完整布局3快照并返回新位置的四个原始页及非执行审查。

    原始页可能含敏感记录，调用方不得打印或写入普通文件。复制不等于实时迁出。
    """
    if len(source) != 0x20000 or source != second:
        raise ValueError('需要一致的128KB双份输入')
    metadata = read_metadata(source)
    if metadata.get('layoutVersion') != 3 or metadata['state'] != 2:
        raise ValueError('仅接受完整的布局3已安装快照')
    if (metadata['bootSha256'] != _sha(source[:0x2000]) or
            metadata['appSha256'] != _sha(source[0x2000:0x2000+metadata['appBytes']])):
        raise ValueError('源Boot或应用摘要与元数据不符')
    if source[NEW_BANKS[0]:NEW_BANKS[0]+4*PAGE] != b'\xff'*(4*PAGE):
        raise ValueError('新银行不是空白，禁止覆盖未知内容')
    main_index, main = active_outbox(source)
    bank_rows, copies = [], []
    for label, old, new in zip(('archive', 'overflow'), OLD_BANKS, NEW_BANKS):
        selected, active = _bank(source, old)
        if active['identityDigest'] != main['identityDigest']:
            raise ValueError('记录银行与主队列的身份域不一致')
        for i in range(2):
            page = bytes(source[old+i*PAGE:old+(i+1)*PAGE])
            parsed = parse_page(page)
            if parsed is not None and parsed['identityDigest'] != main['identityDigest']:
                raise ValueError('记录银行的有效备用页属于其他身份域')
            copies.append(page)
            bank_rows.append(dict(bank=label, index=i, sourceOffset=old+i*PAGE,
                                  targetOffset=new+i*PAGE, sha256=_sha(page),
                                  active=(i == selected), valid=parsed is not None))
    report = dict(schema='TL-LAYOUT4-RECORD-REVIEW/1', sourceSha256=_sha(source),
                  sourceLayout=3, destinationLayout=4, sourceMetadata=metadata,
                  mainActivePage=main_index, mainCount=main['count'],
                  archiveCount=_bank(source, OLD_BANKS[0])[1]['count'],
                  overflowCount=_bank(source, OLD_BANKS[1])[1]['count'], pages=bank_rows,
                  currentPhysicalStateVerified=False, executable=False,
                  flashExecuted=False, recoveryQualified=False,
                  note='仅审查输入快照；必须另行核定实际板端新鲜记录与种子状态')
    return tuple(copies), report
