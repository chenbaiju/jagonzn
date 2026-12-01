"""在Windows/WSL编译当前AT32源码并验证消抖、命令、上行与实际TLS；不访问实物。"""
import argparse
from datetime import datetime, timedelta, timezone
import hashlib
import importlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest


def source_sdk(private_sdk):
    """兼容完整组装视图和公开源码/私有测试分开的工作区。"""
    if (private_sdk / "src/jagonzn_client.c").is_file():
        return private_sdk
    for ancestor in private_sdk.parents:
        candidate = ancestor / "jagonzn-device-sdk/at32"
        if (candidate / "src/jagonzn_client.c").is_file():
            return candidate
    raise ValueError("缺少公开AT32源码，请核对单仓源码目录")


def linux_path(path):
    value = path.resolve().as_posix()
    if len(value) < 3 or value[1:3] != ":/":
        raise ValueError("WSL测试输入必须在Windows本地磁盘")
    return "/mnt/" + value[0].lower() + value[2:]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def fixtures(output):
    """每次生成新的合成CA/证书，不复制旧会话或设备凭据。"""
    from cryptography import x509
    from cryptography.x509.oid import NameOID
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    now = datetime.now(timezone.utc)
    ca_key = ec.generate_private_key(ec.SECP256R1())
    server_key = ec.generate_private_key(ec.SECP256R1())
    ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "AT32 synthetic CA")])

    def authority(key, name):
        return (x509.CertificateBuilder().subject_name(name).issuer_name(name)
                .public_key(key.public_key()).serial_number(x509.random_serial_number())
                .not_valid_before(now - timedelta(days=1)).not_valid_after(now + timedelta(days=30))
                .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
                .sign(key, hashes.SHA256()))

    ca = authority(ca_key, ca_name)
    other_key = ec.generate_private_key(ec.SECP256R1())
    other_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Other synthetic CA")])
    (output / "ca.der").write_bytes(ca.public_bytes(serialization.Encoding.DER))
    (output / "other-ca.der").write_bytes(authority(other_key, other_name).public_bytes(serialization.Encoding.DER))
    (output / "server-key.pem").write_bytes(server_key.private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
    for name, days in (("server", 1), ("expired", -1)):
        certificate = (x509.CertificateBuilder()
                       .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "jg-m01-test.local")]))
                       .issuer_name(ca_name).public_key(server_key.public_key())
                       .serial_number(x509.random_serial_number()).not_valid_before(now - timedelta(days=2))
                       .not_valid_after(now + timedelta(days=days))
                       .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
                       .add_extension(x509.SubjectAlternativeName([x509.DNSName("jg-m01-test.local")]), critical=False)
                       .sign(ca_key, hashes.SHA256()))
        (output / (name + ".pem")).write_bytes(certificate.public_bytes(serialization.Encoding.PEM))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bearssl", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if os.name != "nt":
        raise ValueError("本入口用于Windows/WSL；Linux可直接运行各个宿主测试")
    private_sdk = Path(__file__).resolve().parents[1]
    sdk = source_sdk(private_sdk)
    tests = private_sdk / "tests"
    vendor, output = args.bearssl.resolve(), args.output.resolve()
    lock = json.loads((sdk / "dependencies.lock.json").read_text(encoding="utf-8"))
    head = subprocess.check_output(["git", "-C", str(vendor), "rev-parse", "HEAD"]).decode().strip()
    clean = subprocess.run(["git", "-C", str(vendor), "diff", "--quiet", "HEAD", "--", "inc", "src"])
    if head != lock["bearssl"]["commit"] or clean.returncode or not (vendor / "build/libbearssl.a").is_file():
        raise ValueError("需要锁定提交的未修改BearSSL来源及已构建宿主库")
    if output.exists() or output.is_symlink():
        raise ValueError("输出必须使用新目录，不覆盖已有证据")
    ignored = subprocess.run(["git", "-C", str(sdk), "check-ignore", "-q", "--", str(output)])
    if ignored.returncode:
        raise ValueError("合成证书与测试输出必须位于公开Git忽略目录")
    output.mkdir(parents=True)
    sources = list(sdk.glob("src/*.c")) + list(sdk.glob("src/*.h")) + list(tests.glob("*.c")) + list(tests.glob("*.py"))
    sources += [sdk / "third_party/puff/puff_stream.c", sdk / "third_party/puff/puff_stream.h"]
    sources += [Path(__file__), sdk / "dependencies.lock.json",*sdk.glob("tools/*.py")]
    before = {str(path): digest(path) for path in sources}
    receipt = {"passed": False, "qualification": "Windows/WSL host tests only",
               "hardwareExecuted": False, "platformExecuted": False, "flashExecuted": False,
               "bearsslCommit": head, "librarySha256": digest(vendor / "build/libbearssl.a"),
               "sourceSha256": before, "unitGroups": {}}

    def run(arguments, log, timeout=60):
        result = subprocess.run(arguments, capture_output=True, timeout=timeout)
        (output / log).write_bytes(result.stdout + result.stderr)
        if result.returncode:
            raise ValueError("宿主测试失败，见 " + log)

    try:
        fixtures(output)
        common = ["wsl", "--exec", "gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-DTL_FIXED_FORMAT",
                  "-I" + linux_path(sdk / "src"), "-I" + linux_path(vendor / "inc")]
        sanitizers = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie"]
        run([*common, "-I" + linux_path(vendor / "src"), "-DBR_RDRAND=0", "-DBR_USE_GETENTROPY=0",
             "-DBR_USE_URANDOM=0", "-DBR_USE_WIN32_RAND=0", "-c", linux_path(vendor / "src/rand/sysrng.c"),
             "-o", linux_path(output / "sysrng.o")], "compile-sysrng.log")
        units = [sdk / "src" / ("jagonzn_" + name + ".c")
                 for name in ("client", "mqtt", "bearssl_profile", "lock_uplink", "command", "door", "format")]
        library = [linux_path(output / "sysrng.o"), linux_path(vendor / "build/libbearssl.a")]
        run([*common, *sanitizers, "-DTL_NATIVE_PC_ONLY_LAYOUT4", "-I" + linux_path(sdk / "third_party/puff"),
             linux_path(sdk / "src/jagonzn_upgrade.c"), linux_path(sdk / "third_party/puff/puff_stream.c"),
             linux_path(tests / "pc4_boot_vectors.c"), *library, "-o", linux_path(output / "pc4_boot_vectors")],
            "compile-pc4-boot.log")
        run(["wsl", "--exec", linux_path(output / "pc4_boot_vectors")], "pc4-boot-vectors.log")
        receipt["pc4BootVectorsPassed"] = True
        run([*common, *sanitizers, *(linux_path(path) for path in units), linux_path(tests / "client_host.c"),
             *library, "-o", linux_path(output / "client_host")], "compile-client.log")
        run([*common, *sanitizers, linux_path(sdk / "src/jagonzn_bearssl_profile.c"),
             linux_path(tests / "tls_host.c"), *library, "-o", linux_path(output / "tls_host")], "compile-tls.log")
        for script in ("tls_host_cases.py", "receipt_client_cases.py", "client_host_cases.py", "command_client_cases.py", "door_client_cases.py", "control_client_cases.py"):
            run(["wsl", "--exec", "python3", linux_path(tests / script), linux_path(output)], script + ".log")
            print(script, "PASS", flush=True)
        sys.path.insert(0, str(tests))
        for module_name, names, host in (
                ("door_cases", ("jagonzn_door",), "door_host.c"),
                ("command_cases", ("jagonzn_command", "jagonzn_mqtt", "jagonzn_format"), "command_host.c"),
                ("lock_uplink_cases", ("jagonzn_lock_uplink", "jagonzn_mqtt", "jagonzn_format"), "lock_uplink_host.c"),
                ("uart_cases", ("jagonzn_lock_uart", "jagonzn_lock_uplink", "jagonzn_mqtt", "jagonzn_format"), "uart_host.c")):
            executable = output / (module_name + "_host")
            run([*common, *sanitizers, *(linux_path(sdk / "src" / (name + ".c")) for name in names),
                 linux_path(tests / host), "-o", linux_path(executable)], module_name + "-compile.log")
            module = importlib.import_module(module_name)
            module.EXECUTABLE = executable
            module.RUN = ["wsl", "--exec", linux_path(executable)]
            module.EVIDENCE = []
            stream = io.StringIO()
            result = unittest.TextTestRunner(stream=stream, verbosity=2).run(
                unittest.defaultTestLoader.loadTestsFromTestCase(module.Cases))
            (output / (module_name + ".log")).write_text(stream.getvalue(), encoding="utf-8")
            receipt["unitGroups"][module_name] = {"tests": result.testsRun, "passed": result.wasSuccessful()}
            if not result.wasSuccessful():
                raise ValueError(module_name + "失败，见对应日志")
            print(module_name, result.testsRun, "PASS", flush=True)
        run([*common, *sanitizers, linux_path(sdk / "src/jagonzn_mqtt.c"), linux_path(sdk / "src/jagonzn_format.c"), linux_path(tests / "mqtt_vectors.c"),
             "-o", linux_path(output / "mqtt_vectors")], "compile-mqtt.log")
        run(["wsl", "--exec", linux_path(output / "mqtt_vectors")], "mqtt-vectors.log")
        run([*common, *sanitizers, linux_path(sdk / "src/jagonzn_lock_uart.c"),
             linux_path(sdk / "src/jagonzn_lock_control.c"), linux_path(sdk / "src/jagonzn_format.c"),
             linux_path(tests / "control_vectors.c"),
             "-o", linux_path(output / "control_vectors")], "compile-control.log")
        run(["wsl", "--exec", linux_path(output / "control_vectors")], "control-vectors.log")
        receipt["controlVectorsPassed"] = True
        run([*common, *sanitizers, linux_path(tests / "network_port_vectors.c"),
             "-o", linux_path(output / "network_port_vectors")], "compile-network-port.log")
        run(["wsl", "--exec", linux_path(output / "network_port_vectors")], "network-port-vectors.log")
        receipt["networkPortVectorsPassed"] = True
        run([*common, *sanitizers, linux_path(tests / "network_ip_vectors.c"),
             "-o", linux_path(output / "network_ip_vectors")], "compile-network-ip.log")
        run(["wsl", "--exec", linux_path(output / "network_ip_vectors")], "network-ip-vectors.log")
        receipt["networkIpVectorsPassed"] = True
        run([*common, *sanitizers, linux_path(sdk / "src/jagonzn_lock_uart.c"),
             linux_path(sdk / "src/jagonzn_lock_control.c"), linux_path(sdk / "src/jagonzn_lock_journal.c"),
             linux_path(sdk / "src/jagonzn_format.c"), linux_path(tests / "journal_vectors.c"),
             *library, "-o", linux_path(output / "journal_vectors")],
             "compile-journal.log")
        run(["wsl", "--exec", linux_path(output / "journal_vectors")], "journal-vectors.log")
        receipt["journalVectorsPassed"] = True
        run([*common, *sanitizers, linux_path(sdk / "src/jagonzn_format.c"),
             linux_path(tests / "format_vectors.c"), "-o", linux_path(output / "format_vectors")], "compile-format.log")
        run(["wsl", "--exec", linux_path(output / "format_vectors")], "format-vectors.log")
        receipt["fixedFormatterVectorsPassed"] = True
        run([*common, *sanitizers, linux_path(sdk / "src/jagonzn_format.c"),
             linux_path(tests / "identity_vectors.c"), "-o", linux_path(output / "identity_vectors")],
            "compile-identity.log")
        run(["wsl", "--exec", linux_path(output / "identity_vectors")], "identity-vectors.log")
        receipt["identityVectorsPassed"] = True
        runtime_units = ("command", "mqtt", "format", "lock_uplink", "lock_uart", "lock_control",
                         "lock_journal", "lock_runtime", "lock_seal", "lock_outbox", "quarantine")
        run([*common, *sanitizers, *(linux_path(sdk / "src" / ("jagonzn_"+name+".c")) for name in runtime_units),
             linux_path(tests / "runtime_vectors.c"), *library, "-o", linux_path(output / "runtime_vectors")], "compile-runtime.log")
        run(["wsl", "--exec", linux_path(output / "runtime_vectors"),linux_path(output / "outbox-pages.bin"),
             linux_path(output / "outbox-v5-pages.bin")], "runtime-vectors.log")
        receipt["runtimeVectorsPassed"] = True
        run([*common,*sanitizers,"-DTL_STORAGE_DIAGNOSTICS",
             *(linux_path(sdk / "src" / ("jagonzn_"+name+".c")) for name in runtime_units),
             linux_path(tests / "storage_diagnostic_vectors.c"),*library,
             "-o",linux_path(output / "storage_diagnostic_vectors")],"compile-storage-diagnostic.log")
        run(["wsl","--exec",linux_path(output / "storage_diagnostic_vectors")],"storage-diagnostic-vectors.log")
        receipt["storageDiagnosticVectorsPassed"] = True
        run([*common,*sanitizers,"-DTL_STORAGE_DIAGNOSTICS","-DTL_STACK_WATERMARK","-DTL_COMMAND_FORENSICS","-DTL_UART_DIAGNOSTICS",
             *(linux_path(sdk / "src" / ("jagonzn_"+name+".c")) for name in runtime_units),
             linux_path(tests / "storage_diagnostic_vectors.c"),*library,
             "-o",linux_path(output / "stack_diagnostic_vectors")],"compile-stack-diagnostic.log")
        run(["wsl","--exec",linux_path(output / "stack_diagnostic_vectors")],"stack-diagnostic-vectors.log")
        receipt["stackDiagnosticVectorsPassed"] = True
        run([*common,*sanitizers,linux_path(tests / "stack_watermark_vectors.c"),
             "-o",linux_path(output / "stack_watermark_vectors")],"compile-stack-watermark.log")
        run(["wsl","--exec",linux_path(output / "stack_watermark_vectors")],"stack-watermark-vectors.log")
        receipt["stackWatermarkVectorsPassed"] = True
        run([*common,*sanitizers,"-DTL_STORAGE_DIAGNOSTICS","-DTL_UART_DIAGNOSTICS",
             *(linux_path(sdk / "src" / ("jagonzn_"+name+".c")) for name in runtime_units),
             linux_path(tests / "storage_diagnostic_vectors.c"),*library,
             "-o",linux_path(output / "uart_diagnostic_vectors")],"compile-uart-diagnostic.log")
        run(["wsl","--exec",linux_path(output / "uart_diagnostic_vectors")],"uart-diagnostic-vectors.log")
        receipt["uartDiagnosticVectorsPassed"] = True
        run([*common,*sanitizers,"-DTL_TEST_OPEN_OVERRIDE",
             *(linux_path(sdk / "src" / ("jagonzn_"+name+".c")) for name in runtime_units),
             linux_path(tests / "open_override_vectors.c"),*library,
             "-o",linux_path(output / "open_override_vectors")],"compile-open-override.log")
        run(["wsl","--exec",linux_path(output / "open_override_vectors")],"open-override-vectors.log")
        receipt["openOverrideVectorsPassed"] = True
        run([*common,*sanitizers,"-DTL_DOOR_CONFIRMATION",
             *(linux_path(sdk / "src" / ("jagonzn_"+name+".c")) for name in runtime_units),
             linux_path(tests / "door_confirmation_vectors.c"),*library,
             "-o",linux_path(output / "door_confirmation_vectors")],"compile-door-confirmation.log")
        run(["wsl","--exec",linux_path(output / "door_confirmation_vectors")],"door-confirmation-vectors.log")
        receipt["doorConfirmationVectorsPassed"] = True
        manifest_units=("mqtt","format","lock_uplink","lock_uart","lock_control","lock_outbox")
        run([*common,*sanitizers,*(linux_path(sdk/"src"/("jagonzn_"+name+".c")) for name in manifest_units),
             linux_path(tests/"outbox_manifest.c"),"-o",linux_path(output/"outbox_manifest")],"compile-manifest.log")
        run(["wsl","--exec",linux_path(output/"outbox_manifest"),linux_path(output/"outbox-pages.bin")],"outbox-manifest.json.log")
        manifest=json.loads((output/"outbox-manifest.json.log").read_bytes().splitlines()[0].decode('utf-8'))
        if len(manifest['sources'])!=3 or manifest['sources'][0]['convertResult']>=0 or any(
            len(source['messages'])!=2 for source in manifest['sources'][1:]):
            raise ValueError('真实C来源清单/隔离/原消息重建未通过')
        receipt['pcSourceManifestPassed']=True
        receipt['pcManifestExecutableSha256']=digest(output/'outbox_manifest')
        run(["wsl","--exec",linux_path(output/"outbox_manifest"),linux_path(output/"outbox-v5-pages.bin")],"v5-manifest.json.log")
        mixed=json.loads((output/"v5-manifest.json.log").read_bytes().splitlines()[0].decode('utf-8'))
        if len(mixed['sources'])!=2 or [s['messages'][0]['body']['modelVersion'] for s in mixed['sources']]!=['1.2.0','1.3.0']:
            raise ValueError('v5清单未按来源保留新旧模型')
        receipt['outboxV5ModelsPassed']=True
        # 固件每次只重建一个耐久来源；此配置必须和通用8来源缓存输出一致。
        run([*common,*sanitizers,"-DTL_LOCK_SOURCE_LIMIT=1",
             *(linux_path(sdk/"src"/("jagonzn_"+name+".c")) for name in runtime_units),
             linux_path(tests/"runtime_vectors.c"),*library,"-o",linux_path(output/"runtime_single")],
            "compile-runtime-single.log")
        run(["wsl","--exec",linux_path(output/"runtime_single"),linux_path(output/"outbox-single.bin")],
            "runtime-single.log")
        run([*common,*sanitizers,"-DTL_LOCK_SOURCE_LIMIT=1",
             *(linux_path(sdk/"src"/("jagonzn_"+name+".c")) for name in manifest_units),
             linux_path(tests/"outbox_manifest.c"),"-o",linux_path(output/"manifest_single")],
            "compile-manifest-single.log")
        run(["wsl","--exec",linux_path(output/"manifest_single"),linux_path(output/"outbox-single.bin")],
            "manifest-single.json.log")
        single=json.loads((output/"manifest-single.json.log").read_bytes().splitlines()[0].decode('utf-8'))
        if single!=manifest:
            raise ValueError('单来源临时转换与通用缓存的持久来源/消息不一致')
        receipt['singleSourceScratchProfilePassed']=True
        sys.path.insert(0,str(sdk / "tools"))
        from sealed_user import seal
        from runtime_config import config_blob
        configuration=output / "synthetic-native-config.bin"
        configuration.write_bytes(config_blob(project_key="host_project",device_key="jg_m01_test",client_id="synthetic-seal",
            token="0123456789abcdef"*4,hostname="synthetic.local",broker_ip="192.168.1.2",port=28883,
            ca_dn=b"dn",ca_point=b"\x04"+b"\x01"*64,utc_ms=1791770000999,entropy=b"\x01"*32))
        run([*common,*sanitizers,*(linux_path(path) for path in units),
             linux_path(sdk / "src/jagonzn_lock_seal.c"),linux_path(tests / "seal_interop.c"),
             *library,"-o",linux_path(output / "seal_interop")],"compile-seal-interop.log")
        for name,type_id in (("registerPasswordUser",1),("registerCardUser",2)):
            payload=bytearray([9,1,type_id,0,4,0xD2,0,127,0,0,23,59]+[0]*10)
            if type_id==2: payload[3:7]=bytes.fromhex("001234ab")
            envelope=seal("host_project","jg_m01_test","0123456789abcdef"*4,
                          "01a12baa-6a7a-7000-8000-000000000001",name,payload,bytes(range(12)))
            path=output / (name+".sealed"); path.write_bytes(bytes.fromhex(envelope["sealed"]))
            run(["wsl","--exec",linux_path(output / "seal_interop"),linux_path(path),name,linux_path(configuration)],name+"-interop.log")
        receipt["sealedUserCrossLibraryPassed"] = True
        if before != {str(path): digest(path) for path in sources}:
            raise ValueError("测试期间源码改变，不能认领通过")
        receipt["passed"] = True
    finally:
        (output / "host-receipt.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(1)
