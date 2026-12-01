"""使用参考芯片源码与当前Jagonzn源码重新编译JG-M01开发固件；不连接设备。"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import re
import subprocess
import xml.etree.ElementTree as ET
from pathlib import Path
from artifact_compare import elf_load_image
from baseline import hex_image, AuditError

SDK = Path(__file__).resolve().parents[1]
if not (SDK / "src/jagonzn_client.c").is_file():
    SDK = next((parent / "jagonzn-device-sdk/at32" for parent in SDK.parents
                if (parent / "jagonzn-device-sdk/at32/src/jagonzn_client.c").is_file()), SDK)
PIN = "7bea48e5e850ab4cafbe68d3765cdaba13a86d6f"

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def run(arguments, cwd=None):
    return subprocess.run([str(value) for value in arguments], cwd=cwd, capture_output=True)

def validate_resource_sizes(image_bytes, code, ro, rw, zi, map_text):
    """压缩RW初始化数据时，以实际镜像和map总量核验，不能把执行态RW全算进Flash。"""
    totals = {}
    for kind in ("ROM", "RW"):
        values = re.findall(r"^\s*Total " + kind + r"\s+Size\s+\([^\r\n)]*\)\s+(\d+)\s", map_text, re.M)
        if len(values) != 1:
            raise ValueError("map容量总量缺失或不唯一")
        totals[kind] = int(values[0])
    if (image_bytes <= 0 or image_bytes != totals["ROM"] or
            totals["ROM"] > code + ro + rw or totals["RW"] != rw + zi or
            image_bytes > 0xD800 or totals["RW"] > 0x8000):
        raise ValueError("制品大小或RAM布局不满足容量")
    return totals

def door_build_define(closed_level):
    """未确认极性时禁止沿用旧机型宏或默认值生成新候选。"""
    if type(closed_level) is not int or closed_level not in (0, 1):
        raise ValueError("门磁关门电平必须显式指定为0或1")
    return "-DTL_DOOR_CLOSED_LEVEL=" + str(closed_level)


def unit_optimization(path, vendor, requested, compact):
    """固定锁定依赖的等功能体积配方，不关闭算法或校验。"""
    levels = {
        "src/ssl/ssl_hs_client.c": 2, "src/ec/ec_p256_m31.c": 2,
        "src/int/i31_decmod.c": 2, "src/ssl/prf.c": 2,
        "src/symcipher/aes_ct.c": 1, "src/int/i31_muladd.c": 1,
        "src/hash/multihash.c": 2,
    }
    if compact:
        if path.name in ("jagonzn_slib_material.c", "jagonzn_seed_counter.c", "jagonzn_board_protected_boot.c"):
            return 2
        for name, level in levels.items():
            if path == vendor / name:
                return level
    return requested


def build(args):
    boot_provider = getattr(args, "boot_provider", None)
    link_audit = getattr(args, "autonomous_link_audit", False)
    autonomous = bool(boot_provider) or link_audit
    if link_audit and (boot_provider or not args.boot_package):
        raise ValueError("自主链接审计须绑定布局3且不能注入供应替身；只保留未解决符号及资源诊断，不生成可烧录制品")
    if boot_provider:
        boot_provider=boot_provider.resolve()
        if not boot_provider.is_file() or boot_provider.suffix.lower() != ".c" or not args.boot_package:
            raise ValueError("自主启动须提供真实板级供应C实现并绑定布局3 Boot，不接受缺省测试供应")
    door_define = door_build_define(getattr(args, "door_closed_level", None))
    project = args.baseline_project.resolve()
    vendor = args.bearssl.resolve()
    compiler = args.arm_bin.resolve()
    output = args.output.resolve()
    maximum_bytes = 0x10000 if args.boot_package else 0xD800
    boot_info = None
    if args.boot_package:
        boot_dir=args.boot_package.resolve()
        boot_info=json.loads((boot_dir/"build-receipt.json").read_text())
        if boot_info.get("linkExit") != 0 or not boot_info.get("axfHexBinIdentical") or boot_info.get("layoutVersion") not in (2,3,4) or \
            digest(boot_dir/"boot.bin") != boot_info.get("binarySha256") or digest(boot_dir/"shared.symdefs") != boot_info.get("bootAbiSha256"):
            raise ValueError("新分区应用必须绑定完整匹配的Boot开发制品")
        if boot_info.get("layoutVersion")==3: maximum_bytes=0x14000
        if boot_info.get("layoutVersion")==4: maximum_bytes=0x15000
        if args.diagnostic_budget or args.core_budget:
            raise ValueError("Boot绑定构建不混用布局外诊断/组件保留试验")
    if output.exists(): raise ValueError("候选输出目录已存在，请指定新目录")
    if not (vendor / "inc/bearssl.h").is_file(): raise ValueError("缺少固定BearSSL来源")
    head = run(["git", "-C", vendor, "rev-parse", "HEAD"])
    clean = run(["git", "-C", vendor, "diff", "--quiet", "HEAD", "--", "inc", "src"])
    if head.returncode or head.stdout.decode().strip() != PIN or clean.returncode:
        raise ValueError("BearSSL提交或源码与锁文件不一致")
    version = run([compiler / "armcc.exe", "--vsn"])
    if version.returncode or b"ARM Compiler 5.06 update 6 (build 750)" not in version.stdout + version.stderr:
        raise ValueError("必须使用匹配u6/build750编译器")
    tree = ET.parse(project / "ZN-DM08-IV.uvprojx")
    targets = [t for t in tree.findall(".//Target") if t.findtext("TargetName") == "RCU_bootloader_256K"]
    if len(targets) != 1: raise ValueError("目标不唯一")
    target = targets[0]
    region = target.find(".//OCR_RVCT4")
    if region is None or int(region.findtext("StartAddress"), 0) != 0x08002000 or int(region.findtext("Size"), 0) != 0xD800:
        raise ValueError("应用区必须保持0x08002000/54KB")
    scatter = (project / "_build/APP_MCU.sct").read_text()
    if not re.search(r"LR_IROM1\s+0x08002000\s+0x0000D800", scatter, re.I):
        raise ValueError("实际scatter不满足54KB布局")
    flags = ["--cpu", "Cortex-M4", "--thumb", "--c99", "-O"+str(args.optimization), "-Ospace", "--split_sections", "--bss_threshold=0"]
    board_options = target.find(".//Cads/VariousControls")
    includes = ["-I" + str((project / p).resolve()) for p in board_options.findtext("IncludePath").split(";") if p]
    defines = ["-D" + re.sub(r"\s+", "", p) for p in board_options.findtext("Define").split(",") if p.strip()]
    vendor_flags = ["-DBR_USE_UNIX_TIME=0", "-DBR_USE_WIN32_TIME=0", "-DBR_USE_URANDOM=0",
                    "-DBR_USE_WIN32_RAND=0", "-DBR_USE_GETENTROPY=0", "-DBR_RDRAND=0",
                    "-I"+str(vendor / "inc"), "-I"+str(vendor / "src"), "-I"+str(SDK / "src")]
    output.mkdir(parents=True)
    (output / "objects").mkdir()
    # 为无秘密的热复位诊断划出SRAM末尾64字节；应用Flash布局保持不变。
    ram_region = re.compile(r"(RW_IRAM1\s+0x20000000\s+)0x00008000", re.I)
    if len(ram_region.findall(scatter)) != 1:
        raise ValueError("无法唯一确认32KB SRAM区域")
    diagnostic_scatter = ram_region.sub(r"\g<1>0x00007FC0", scatter)
    if args.boot_package:
        size = {2:"0x00010000", 3:"0x00014000", 4:"0x00015000"}[boot_info["layoutVersion"]]
        diagnostic_scatter = re.sub(r"0x0000D800", size, diagnostic_scatter, flags=re.I)
    if args.diagnostic_budget:
        diagnostic_scatter = re.sub(r"0x0000D800", "0x00018000", diagnostic_scatter, flags=re.I)
    insert_at = diagnostic_scatter.rfind("}")
    diagnostic_scatter = diagnostic_scatter[:insert_at] + "\n  RW_TRACE 0x20007FC0 UNINIT 0x40 { *(TL_RESET_TRACE) }\n" + diagnostic_scatter[insert_at:]
    (output / "test-mqtt.sct").write_text(diagnostic_scatter)
    source_root = project.parents[2]
    if output.is_relative_to(source_root) or output.is_relative_to(vendor):
        raise ValueError("输出必须位于基线和依赖源码目录之外")
    # 原程序只提供芯片库、启动向量、时钟与WCH命令驱动来源；全部重新编译。
    chip = project.parents[1] / "Libraries"
    source_paths = {row.findtext("FileName"): (project / row.findtext("FilePath").replace("\\", "/")).resolve()
                    for row in target.findall(".//File") if row.findtext("FilePath")}
    driver_names = ["system_at32f4xx.c", "at32f4xx_flash.c", "at32f4xx_rcc.c", "at32f4xx_gpio.c",
                    "at32f4xx_usart.c", "at32f4xx_iwdg.c", "misc.c"]
    drivers = [source_paths[name] for name in driver_names]
    if args.boot_package:
        drivers = [p for p in drivers if p.name != "at32f4xx_flash.c"]
    startup = source_paths["startup_at32f415cbt7.s"]
    includes = ["-I"+str(path) for path in [chip, chip / "AT32F4xx_StdPeriph_Driver/inc",
                chip / "CMSIS/CM4/DeviceSupport", chip / "CMSIS/CM4/CoreSupport",
                source_root / "GeneralFun/CH395/PUB"]]
    defines = ["-DAT32F415CBT7", "-DUSE_STDPERIPH_DRIVER", "-DAT_START_F415_V1_0", door_define]
    if args.boot_package:
        # 每次由耐久来源独立创建转换器；9条持久队列不受临时缓存容量影响。
        defines.extend(("-DTL_NATIVE_V2_SHARED_ABI", "-DTL_LOCK_SOURCE_LIMIT=1"))
        if boot_info.get("layoutVersion")==3: defines.append("-DTL_NATIVE_PC_ONLY_LAYOUT3")
        if boot_info.get("layoutVersion")==4: defines.append("-DTL_NATIVE_PC_ONLY_LAYOUT4")
    if autonomous:
        if boot_info.get("layoutVersion") not in (3,4): raise ValueError("自主启动仅支持布局3或实验布局4")
        defines.append("-DTL_AUTONOMOUS_BOOT")
    if getattr(args,"storage_diagnostics",False):
        if not autonomous: raise ValueError("存储诊断仅用于真实片内供应的自主启动候选")
        defines.append("-DTL_STORAGE_DIAGNOSTICS")
    if getattr(args,"stack_watermark",False):
        if not getattr(args,"storage_diagnostics",False):
            raise ValueError("栈水位测量须启用受控诊断日志")
        defines.append("-DTL_STACK_WATERMARK")
    if getattr(args,"command_forensics",False):
        if not getattr(args,"storage_diagnostics",False):
            raise ValueError("命令诊断须启用受控诊断日志")
        defines.append("-DTL_COMMAND_FORENSICS")
    if getattr(args,"uart_diagnostics",False):
        if not getattr(args,"storage_diagnostics",False):
            raise ValueError("UART分类诊断须启用受控诊断日志")
        defines.append("-DTL_UART_DIAGNOSTICS")
    if getattr(args,"tx_diagnostics",False):
        if not getattr(args,"uart_diagnostics",False):
            raise ValueError("TX诊断须启用UART分类诊断")
        defines.append("-DTL_TX_DIAGNOSTICS")
    if getattr(args,"door_confirmation",False):
        defines.append("-DTL_DOOR_CONFIRMATION")
    if getattr(args,"test_open_override",False):
        if not (getattr(args,"command_forensics",False) and boot_info and boot_info.get("layoutVersion")==4):
            raise ValueError("一次性OPEN覆盖仅限布局4命令取证实验候选")
        defines.append("-DTL_TEST_OPEN_OVERRIDE")
    driver_inputs = set(drivers + [startup, source_root / "GeneralFun/CH395/PUB/CH395CMD.C"])
    for option in includes:
        driver_inputs.update(p for p in Path(option[2:]).rglob("*") if p.is_file() and p.suffix.lower() == ".h")
    driver_hashes = {str(p): digest(p) for p in sorted(driver_inputs)}
    units = [(p, flags + vendor_flags) for p in sorted((vendor / "src").rglob("*.c"))
             if not (args.boot_package and p.name == "sha2small.c")]
    units += [(p, flags + vendor_flags + includes + defines) for p in [
        SDK / "src/jagonzn_bearssl_profile.c", SDK / "src/jagonzn_client.c",
        SDK / "src/jagonzn_mqtt.c", SDK / "src/jagonzn_lock_uplink.c", SDK / "src/jagonzn_command.c",
        SDK / "src/jagonzn_door.c", SDK / "src/jagonzn_lock_uart.c", SDK / "src/jagonzn_lock_control.c",
        SDK / "src/jagonzn_board_main.c", SDK / "src/jagonzn_board_port.c",
        SDK / "src/jagonzn_lock_journal.c", SDK / "src/jagonzn_format.c",
        SDK / "src/jagonzn_lock_runtime.c", SDK / "src/jagonzn_lock_seal.c",
        SDK / "src/jagonzn_lock_outbox.c", SDK / "src/jagonzn_quarantine.c", *drivers]]
    if autonomous:
        from build_bootstrap_components import NAMES
        units += [(SDK / "src" / ("jagonzn_"+name+".c"), flags+vendor_flags+includes+defines) for name in NAMES]
        if boot_provider: units.append((boot_provider,flags+vendor_flags+includes+defines))
    units.append((startup, ["--cpu", "Cortex-M4", "--pd", "__MICROLIB SETA 1"]))
    names = [p.stem.lower() for p, _ in units]
    if len(set(names)) != len(names): raise ValueError("对象名称重复")

    def compile_unit(unit):
        path, options = unit
        selected = unit_optimization(path, vendor, args.optimization, args.compact_code)
        options=["-O"+str(selected) if option in ("-O1","-O2","-O3") else option for option in options]
        obj = output / "objects" / (path.stem.lower() + ".o")
        executable = "armasm.exe" if path.suffix.lower() == ".s" else "armcc.exe"
        completed = run([compiler / executable, *options, *([] if executable == "armasm.exe" else ["-c"]), path, "-o", obj])
        (output / "objects" / (path.stem.lower() + ".log")).write_bytes(completed.stdout + completed.stderr)
        return {"source": str(path), "sha256": digest(path), "exit": completed.returncode,
                "optimization":None if path.suffix.lower()==".s" else selected,
                "object": str(obj), "objectSha256": digest(obj) if obj.exists() else None}

    source_files = [p for p, _ in units]
    if getattr(args,"stack_watermark",False):
        source_files.append(SDK / "src/jagonzn_stack_watermark.h")
    source_hashes = {str(p): digest(p) for p in source_files}
    if args.multifile:
        combined = output / "objects/combined.o"
        separate = [unit for unit in units if unit[0].is_relative_to(vendor) or unit[0] in drivers or unit[0].suffix.lower() == ".s" or
                    unit[0].name in ("jagonzn_board_main.c", "jagonzn_board_port.c", "jagonzn_config_flash.c", "jagonzn_time_ch395.c", "jagonzn_slib_material.c", "jagonzn_seed_counter.c") or (boot_provider and unit[0] == boot_provider)]
        # 组合单元同样必须使用共享ABI及板型宏，不能退回独立SHA/CRC实现。
        arguments = [*flags, *vendor_flags, *includes, *defines, "--multifile", "-c",
                     *(str(unit[0]) for unit in units if unit not in separate), "-o", str(combined)]
        (output / "multifile.via").write_text("\n".join('"'+a+'"' for a in arguments))
        completed = run([compiler / "armcc.exe", "--via", output / "multifile.via"])
        (output / "objects/combined.log").write_bytes(completed.stdout + completed.stderr)
        results = [{"source": "explicit current portable C translation units", "exit": completed.returncode,
                    "object": str(combined), "objectSha256": digest(combined) if combined.exists() else None}]
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            results.extend(pool.map(compile_unit, separate))
    else:
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            results = list(pool.map(compile_unit, units))
    receipt = {"bearsslCommit": PIN, "qualification": "experimental-not-hardware-qualified",
               "flashExecuted": False, "baselineProject": str(project), "compile": results,
               "uplinkScratchSourceLimit":1 if args.boot_package else 8,
               "doorClosedLevel": args.door_closed_level, "doorPolaritySelection": "explicit-build-input"}
    (output / "build-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
    if any(row["exit"] for row in results): raise ValueError("存在编译错误，见逐单元日志")
    if source_hashes != {str(p): digest(p) for p in source_files}:
        raise ValueError("构建期间源码改变")
    receipt["sourceSha256"] = source_hashes
    receipt["multifile"] = args.multifile
    receipt["compileDefines"] = defines
    receipt["compactCodeProfile"] = "measured-seven-units-20261019+protected-units-20261023" if args.compact_code else None
    # 零初始化标量统一进入BSS，由标准启动清零；不再占用Flash加载字节。
    receipt["compilerFlags"] = flags
    receipt["zeroInitializedBssThreshold"] = 0
    receipt["builderSha256"] = digest(Path(__file__))
    if driver_hashes != {str(p): digest(p) for p in sorted(driver_inputs)}:
        raise ValueError("构建期间芯片驱动来源发生改变")
    receipt["driverSourceSha256"] = driver_hashes
    receipt["baselineObjects"] = []
    receipt["legacyApplicationLinked"] = False
    receipt["hardwareDriverMode"] = "Jagonzn port plus freshly compiled pinned chip/WCH sources"
    receipt["fullFeatureImplemented"] = False
    receipt["coreCapacityOnly"] = args.core_budget
    receipt["diagnosticBudgetOnly"] = args.diagnostic_budget
    receipt["uartDiagnosticsEnabled"] = bool(getattr(args, "uart_diagnostics", False))
    receipt["txDiagnosticsEnabled"] = bool(getattr(args, "tx_diagnostics", False))
    receipt["doorConfirmationEnabled"] = bool(getattr(args, "door_confirmation", False))
    receipt["notFlashable"] = args.diagnostic_budget or link_audit or bool(boot_info and boot_info.get("layoutVersion")==4)
    receipt["autonomousLinkAuditOnly"] = link_audit
    receipt["autonomousStartupEnabled"] = autonomous
    receipt["realBoardProviderSupplied"] = bool(boot_provider)
    if args.boot_package:
        receipt.update(layoutVersion=boot_info["layoutVersion"], originalLayoutCompatible=False, requiresPackageReview=True,
                       bootBinarySha256=boot_info["binarySha256"], bootAbiSha256=boot_info["bootAbiSha256"])
    lnp = "\n".join('"' + Path(row["object"]).as_posix() + '"' for row in results)
    if args.boot_package: lnp += '\n"'+(boot_dir/"shared.symdefs").as_posix()+'"\n'
    lnp += ('\n--cpu=Cortex-M4 --fpu=SoftVFP --library_type=microlib --strict --scatter "' +
            (output / "test-mqtt.sct").as_posix() + '"\n' +
            '--summary_stderr --info summarysizes --map --load_addr_map_info --xref --callgraph --symbols\n' +
            '--info sizes --info totals --info unused --info veneers\n--list "' +
            (output / "test-mqtt.map").as_posix() + '" -o "' + (output / "test-mqtt.axf").as_posix() + '"\n')
    if args.core_budget:
        lnp += '\n'.join('--keep="' + name + '.o(*)"' for name in (
            "jagonzn_lock_control", "jagonzn_lock_journal", "jagonzn_lock_uplink")) + '\n'
    (output / "test-mqtt.lnp").write_text(lnp)
    linked = run([compiler / "armlink.exe", "--via", output / "test-mqtt.lnp"], project)
    (output / "link.log").write_bytes(linked.stdout + linked.stderr)
    receipt["linkExit"] = linked.returncode
    (output / "build-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
    if linked.returncode: raise ValueError("链接失败，见link.log")
    if link_audit:
        raise ValueError("自主链接审计不生成可烧录制品；必须提供已审查的真实保护供应实现重新统一构建")
    if args.diagnostic_budget:
        map_text = (output / "test-mqtt.map").read_text()
        totals = {kind: int(re.search(r"^\s*Total " + kind + r"\s+Size\s+\([^\r\n)]*\)\s+(\d+)\s", map_text, re.M)[1])
                  for kind in ("ROM", "RW")}
        if totals["RW"] > 0x8000: raise ValueError("诊断RAM仍须符合实际32KB物理边界")
        receipt.update(linkerResourceTotals=totals, applicationBytes=totals["ROM"], staticRamBytes=totals["RW"],
                       originalApplicationMaximumBytes=0xD800, originalLimitExceededBytes=max(0,totals["ROM"]-0xD800),
                       binaryGenerated=False, runtimeRamPeakVerified=False, stackIncludedBytes=8192)
        (output / "build-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
        print(f"仅资源诊断：ROM {totals['ROM']}，RAM {totals['RW']}；无BIN/HEX，不可烧录")
        return
    converted = run([compiler / "fromelf.exe", "--bin", "--output", output / "test-mqtt.bin", output / "test-mqtt.axf"])
    if converted.returncode: raise ValueError("BIN生成失败")
    converted = run([compiler / "fromelf.exe", "--i32", "--output", output / "test-mqtt.hex", output / "test-mqtt.axf"])
    if converted.returncode: raise ValueError("HEX生成失败")
    sizes = re.search(rb"Code=(\d+) RO-data=(\d+) RW-data=(\d+) ZI-data=(\d+)", linked.stdout + linked.stderr)
    code, ro, rw, zi = map(int, sizes.groups())
    image = (output / "test-mqtt.bin").read_bytes()
    region = {"start": 0x08002000, "size": maximum_bytes, "endExclusive": 0x08002000+maximum_bytes}
    axf_image, axf_details = elf_load_image((output / "test-mqtt.axf").read_bytes(), region)
    if axf_image != image or hex_image(output / "test-mqtt.hex", region) != image:
        raise ValueError("AXF/HEX/BIN不一致")
    symbols = {}
    map_text = (output / "test-mqtt.map").read_text()
    if args.boot_package:
        resources={kind:int(re.search(r"^\s*Total "+kind+r"\s+Size\s+\([^\r\n)]*\)\s+(\d+)\s",map_text,re.M)[1]) for kind in ("ROM","RW")}
        if resources["ROM"]!=len(image) or len(image)>maximum_bytes or resources["RW"]!=rw+zi or rw+zi>0x8000:
            raise ValueError("新布局整机容量不满足物理边界")
    else:
        resources = validate_resource_sizes(len(image), code, ro, rw, zi, map_text)
    for name in ["tl_ram_config", "tl_ram_features", "tl_ram_confirmation", "tl_millis", "tl_board_phase", "tl_board_error", "tl_board_ip", "tl_diagnostics", "tl_board_trace", "tl_previous_boot", "tl_retained_trace", "tl_board_uart"]:
        match = re.search(r"^\s*" + name + r"\s+(0x[0-9a-fA-F]+)\s+Data\s+(\d+)", map_text, re.M)
        if not match: raise ValueError("缺少台架诊断符号")
        symbols[name] = {"address": int(match[1], 16), "bytes": int(match[2])}
    if symbols["tl_retained_trace"] != {"address": 0x20007FC0, "bytes": 64}:
        raise ValueError("热复位诊断区布局不匹配")
    receipt.update(applicationBytes=len(image), staticRamBytes=rw+zi, headroomBytes=maximum_bytes-len(image),
                   binarySha256=digest(output / "test-mqtt.bin"), stackIncludedBytes=8192,
                   runtimeRamPeakVerified=False, axfHexBinIdentical=True, axf=axf_details, debugSymbols=symbols,
                   linkerResourceTotals=resources,
                   sourceInputs=[{"path": str(p), "sha256": digest(p)} for p in source_files])
    receipt['outboxReadFormats']=[3,4,5]
    receipt['outboxSchemaSourceSha256']=digest(SDK/'src/jagonzn_lock_outbox.c')
    (output / "build-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(f"开发候选已生成：Flash {len(image)}/{maximum_bytes}，静态RAM {rw+zi}/32768；未烧录")

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-project", "--baseline-project", dest="baseline_project", type=Path, required=True)
    parser.add_argument("--core-budget", action="store_true", help="保留控制/日志/转换组件估算容量；不是功能接线完成或可烧录资格")
    parser.add_argument("--optimization", type=int, choices=(1, 2, 3), default=3, help="对等功能编译容量比较，不改变Flash限额")
    parser.add_argument("--multifile", action="store_true", help="显式ARMCC跨模块优化，保留所选布局硬限额及Boot共享ABI核验")
    parser.add_argument("--compact-code",action="store_true",help="固定已测BearSSL及板级单元使用已测O1/O2体积配方，逐单元记录；不改变算法或容量")
    parser.add_argument("--diagnostic-budget", action="store_true", help="仅估算超限整机ROM/RAM，不生成BIN/HEX，不改变物理布局或烧录资格")
    parser.add_argument("--boot-package",type=Path,help="显式绑定新v2分区Boot及共享ABI；不是物理迁移或烧录许可")
    parser.add_argument("--door-closed-level", type=int, choices=(0, 1), required=True,
                        help="经实物对照的PB3关门电平；本次实物靠近为1，不按旧机型猜测极性")
    parser.add_argument("--autonomous-link-audit",action="store_true",help="不注入供应替身，尝试全量自主启动链接并保留真实阻塞；绝不生成BIN/HEX")
    parser.add_argument("--boot-provider",type=Path,help="真实受保护配置/凭据/种子及早期分区供应实现；启用自主启动并纳入全部组件，不提供测试默认值")
    parser.add_argument("--storage-diagnostics",action="store_true",help="显式启用经认证运行日志的有界存储状态诊断")
    parser.add_argument("--stack-watermark",action="store_true",help="实验候选：记录main之后写过的栈范围下界")
    parser.add_argument("--command-forensics",action="store_true",help="实验候选：只读记录未决数量、隔离状态及回包计数")
    parser.add_argument("--uart-diagnostics",action="store_true",help="实验候选：经受控日志记录UART未知命令/Path/Sta分类计数，不输出载荷")
    parser.add_argument("--tx-diagnostics",action="store_true",help="实验候选：在UART诊断中追加命令UART写尝试计数/末次命令元数据，不含载荷")
    parser.add_argument("--door-confirmation",action="store_true",help="JT808式门磁确认：开锁须门关基线并见门磁变开，关锁须门开基线并见门磁变关；ACK不单独完成")
    parser.add_argument("--test-open-override",action="store_true",help="仅布局4取证实验：允许一个新ID OPEN越过单条历史OPEN隔离；使用后耐久OPEN计数使覆盖入口在重启后关闭")
    parser.add_argument("--bearssl", type=Path, required=True)
    parser.add_argument("--arm-bin", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    try:
        build(parser.parse_args())
    except (ValueError, OSError, ET.ParseError, AuditError) as error:
        parser.exit(2, str(error) + "\n")
