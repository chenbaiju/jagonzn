---
aliases:
  - AT32 智能锁 Windows 编译与烧录完整指南
tags:
  - device-sdk
  - smart-lock
  - at32
  - flashing
  - windows
audience: embedded-firmware-engineer
status: active
last_updated: 2026-12-01
---

# 安智云（jagonzn-service）AT32 智能锁 Windows 编译与烧录完整指南

> **适用对象**：嵌入式固件开发工程师、测试与产线维护工程师。
> **配套文档**：设备端 MQTT 接入与代码复用见 [AT32 智能锁嵌入式 MQTT SDK 开发与接入指南](AT32_EMBEDDED_MQTT_SDK_GUIDE.md)；全部 77 个源码文件清单与报文样例见 [AT32 SDK 详细参考附录](AT32_EMBEDDED_SDK_REFERENCE_APPENDIX.md)；平台侧建模型与测试矩阵见 [AT32 平台侧建模与测试联调指南](AT32_PLATFORM_MODEL_AND_QA_GUIDE.md)。

---

## 1. Windows 软硬件环境准备

### 1.1 必备软件与工具链

| 工具 / 依赖 | 锁定版本 / 要求 | 说明 |
| --- | --- | --- |
| **Keil MDK 5** | uVision 5（含 **ARM Compiler 5.06 update 6 build 750**） | 记下 `armcc.exe` / `armlink.exe` 所在目录（例如 `D:\Keil_v5\ARM\ARMCC\bin`） |
| **AT32 芯片支持包** | `ArteryTek.AT32F415_DFP 2.1.8` | 提供 `AT32F415 128kB Flash` 烧录算法及芯片定义 |
| **SEGGER J-Link 套件** | 含 `JLink.exe`、`JFlash.exe` 与 USB 驱动 | 例如 `C:\Program Files\SEGGER\JLink\JLink.exe` |
| **Python 3** | Python 3.10+ | 安装脚本依赖：`py -3 -m pip install -r jagonzn-device-sdk\at32\tools\requirements-bootstrap.txt` |
| **原厂参考工程** | 含 `ZN-DM08-IV.uvprojx`、`at32f4xx.h`、CH395 驱动 | 本仓不内置芯片厂商库与沁恒 CH395 驱动，编译时通过 `--reference-project` 指定 |
| **BearSSL 源码** | MIT 协议，锁定 commit `7bea48e5e850ab4cafbe68d3765cdaba13a86d6f` | 见 [dependencies.lock.json](../at32/dependencies.lock.json)，需单独拉取 |

拉取锁定版本 BearSSL（PowerShell）：
```powershell
git clone https://www.bearssl.org/git/BearSSL D:\at32-deps\bearssl
cd D:\at32-deps\bearssl
git checkout 7bea48e5e850ab4cafbe68d3765cdaba13a86d6f
```

### 1.2 硬件连接检查

1. **电源与网络**：网口板接入 **12V 直流电源**，插好局域网网线；
2. **SWD 调试线**：J-Link 仿真器通过 SWD 4 线（`VTref`、`SWDIO`、`SWCLK`、`GND`）接牢至网口板 SWD 座，USB 接入 Windows；
3. **核对探针序列号**：在命令行运行 `JLink.exe` 查看 `S/N`（即后续命令中的 `$PROBE_SN`）；
4. **安全前提**：确认锁具当前处于空闲状态，无人同时操作门锁或派发平台指令。

### 1.3 定义通用路径变量（PowerShell）

> **强制约束**：本项目全部构建、备份、审查与烧录脚本均要求 `--output` 为 **受 Git 忽略（如 `logs\...`）且尚未创建的新目录**，防止覆盖历史证据或将敏感备份误提交至 Git。

在 `jagonzn` 仓库根目录打开 PowerShell，先定义路径变量（按本机实际路径调整）：
```powershell
$REF_PROJ  = "D:\MQTT\project\AT32415_ZN_DM08_PRO\AT32415_ZN_DM08_PRO\AT32F4xx\1.ZN-DM08\1.ZN-DM08-IV"
$BEARSSL   = "D:\at32-deps\bearssl"
$ARM_BIN   = "D:\Keil_v5\ARM\ARMCC\bin"
$JLINK     = "C:\Program Files\SEGGER\JLink\JLink.exe"
$PROBE_SN  = 4025066983   # 替换为本机 J-Link 实际序列号
$RUN       = "logs\at32-flash-20261201"
```

---

## 2. 场景选择速览

| 烧录场景 | 适用情况 | 对应章节 |
| --- | --- | --- |
| **流程 A：无读保护开发板（Python + J-Link 自动化）** | 首次迁移、保留 8KB Bootloader 与尾部业务记录页、带整片 128KB 读回核验 | [第 3 章](#3-流程-a常规无保护开发板烧录layout-3-推荐标准流程) |
| **流程 B：已开启 FAP + sLib 硬件保护的自主启动板** | 断电后无需 J-Link 即可自主联网上线、整片解保护重建与重设硬件保护 | [第 4 章](#4-流程-b已开启-fap--slib-保护的自主启动板烧录layout-4) |
| **流程 C：Keil uVision5 / J-Flash 直接烧录调试** | 嵌入式工程师改代码、单步仿真调试（跳过 Bootloader 验签，单镜像起于 `0x08000000`） | [第 5 章](#5-流程-c嵌入式工程师日常快速开发keil-uvision5--j-flash-直接烧录) |

---

## 3. 流程 A：常规无保护开发板烧录（Layout 3，推荐标准流程）

适用于未开启芯片读保护（FAP/sLib）的测试板，共 6 步，全程只读留底、校验摘要并保护末尾业务记录页。

### 第 1 步：只读双备份原板 128KB Flash（强烈建议首次操作先留底）
```powershell
py -3 jagonzn-device-sdk\at32\tools\native_pc_read.py `
  --jlink "$JLINK" `
  --probe-serial $PROBE_SN `
  --output "$RUN\backup-before"
```
- 连续两次读取 `0x08000000..0x08020000`，自动比对两份镜像完全一致后产出 `main-flash-before-1.bin`、`main-flash-before-2.bin` 与 `read-receipt.json`。

### 第 2 步：编译 8KB Bootloader（Layout 3）
```powershell
py -3 jagonzn-device-sdk\at32\tools\build_boot_candidate.py `
  --reference-project "$REF_PROJ" `
  --bearssl "$BEARSSL" `
  --arm-bin "$ARM_BIN" `
  --pc-only-layout3 `
  --output "$RUN\boot"
```
- 产出 8KB Bootloader 镜像与共享校验 ABI 清单（`build-receipt.json`）。

### 第 3 步：编译应用程序（Application）
```powershell
py -3 jagonzn-device-sdk\at32\tools\build_test_candidate.py `
  --reference-project "$REF_PROJ" `
  --bearssl "$BEARSSL" `
  --arm-bin "$ARM_BIN" `
  --boot-package "$RUN\boot" `
  --door-closed-level 1 `
  --multifile `
  --compact-code `
  --door-confirmation `
  --output "$RUN\app"
```
- 关键参数说明：
  - `--door-closed-level 1`：门磁关闭时的 GPIO 电平（须按实测极性显式填 `0` 或 `1`，实测 JG-M01 贴合关门为 `1`）；
  - `--multifile --compact-code`：启用已验证的 ARMCC 体积优化配方；
  - `--door-confirmation`：启用 JT808 式门磁跃迁确认模式（开锁须门关→变开，关锁须门开→变关）；
  - 可选诊断开关：`--storage-diagnostics`、`--uart-diagnostics`、`--command-forensics`、`--stack-watermark`（注意 AT32F415 128KB 容量余量极窄，新增开关须核对 `.map` ROM/RAM 体积）。

### 第 4 步：生成离线分区审查包与烧录计划
```powershell
# 4.1 校验 Boot/App/元数据一致性并组装 128KB 离线审查镜像
py -3 jagonzn-device-sdk\at32\tools\native_package.py `
  --boot-package "$RUN\boot" `
  --app-package "$RUN\app" `
  --original-a "$RUN\backup-before\main-flash-before-1.bin" `
  --original-b "$RUN\backup-before\main-flash-before-2.bin" `
  --output "$RUN\pkg"

# 4.2 生成 J-Link 写入计划（首次切换分区填 migration，同布局升级填 update，故障恢复填 recover）
py -3 jagonzn-device-sdk\at32\tools\native_pc_upgrade.py `
  --package "$RUN\pkg" `
  --target-a "$RUN\backup-before\main-flash-before-1.bin" `
  --target-b "$RUN\backup-before\main-flash-before-2.bin" `
  --mode update `
  --probe-serial $PROBE_SN `
  --output "$RUN\plan"
```
- 查看 `$RUN\plan\pc-upgrade-plan.json`，记录其中的 `desiredFlashSha256`。

### 第 5 步：执行 J-Link 烧录并整片 128KB 读回校验
```powershell
$DESIRED_SHA = "<填入 pc-upgrade-plan.json 中的 desiredFlashSha256>"

py -3 jagonzn-device-sdk\at32\tools\native_pc_execute.py `
  --plan "$RUN\plan" `
  --jlink "$JLINK" `
  --approved-desired-sha "$DESIRED_SHA" `
  --execute `
  --lock-idle `
  --output "$RUN\flash-result"
```
- 脚本自动完成暂停 CPU → 按批准清单烧录 Boot/App/元数据（保留末尾业务页）→ 整片 128KB 读回与目标 SHA-256 逐字节比对一致。

### 第 6 步：RAM 置备配网并验证上线（仅 RAM 调试模式需要）
若第 3 步未启用自主启动（未传 `--boot-provider`），复位后固件会停在等待 RAM 配置状态。使用 [native_provision.py](../at32/tools/native_provision.py) 经 J-Link 注入网络、CA、凭据、UTC 时间与随机种子：
```powershell
$APP_SHA = "<填入 $RUN\app\build-receipt.json 中的 applicationSha256>"

py -3 jagonzn-device-sdk\at32\tools\native_provision.py `
  --application "$RUN\app" `
  --boot "$RUN\boot" `
  --approved-app-sha "$APP_SHA" `
  --jlink "$JLINK" `
  --probe-serial $PROBE_SN `
  --identity "<设备身份JSON路径>" `
  --credential "<DPAPI加密凭据路径>" `
  --anchor "<CA信任锚JSON路径>" `
  --qualifications "<功能配置JSON路径>" `
  --broker-ip "<安智云Broker IPv4>" `
  --port 18883 `
  --host-clock-uncertainty-ms 100 `
  --reset `
  --provision `
  --output "$RUN\provision"
```
- 在安智云控制台（`jagonzn-console`）确认设备状态转为 `ONLINE`，下发 `readDoorState`、`readFirmwareVersion` 与 `readRelockDelay` 验证闭环。

---

## 4. 流程 B：已开启 FAP + sLib 保护的自主启动板烧录（Layout 4）

适用于启用了片内低级读保护（FAP）与 sLib 安全区的自主冷启动固件（断电重启后无需 J-Link 即可自主恢复配置、授时并连入安智云）。

### 第 1 步：编译 Layout 4 Bootloader 与自主启动应用
```powershell
# 1.1 编译 Layout 4 Bootloader
py -3 jagonzn-device-sdk\at32\tools\build_boot_candidate.py `
  --reference-project "$REF_PROJ" `
  --bearssl "$BEARSSL" `
  --arm-bin "$ARM_BIN" `
  --pc-only-layout4 `
  --output "$RUN\l4-boot"

# 1.2 编译带片内保护供应实现的 Application
py -3 jagonzn-device-sdk\at32\tools\build_test_candidate.py `
  --reference-project "$REF_PROJ" `
  --bearssl "$BEARSSL" `
  --arm-bin "$ARM_BIN" `
  --boot-package "$RUN\l4-boot" `
  --boot-provider "jagonzn-device-sdk\at32\src\jagonzn_board_protected_boot.c" `
  --door-closed-level 1 `
  --multifile `
  --compact-code `
  --storage-diagnostics `
  --door-confirmation `
  --output "$RUN\l4-app"
```

### 第 2 步：构造并 DPAPI 封存 128KB 完整目标镜像
```powershell
py -3 jagonzn-device-sdk\at32\tools\prepare_layout4_snapshot.py `
  --source-dpapi "<历史快照DPAPI文件>" `
  --source-sha256 "<源128KB镜像SHA256>" `
  --boot "$RUN\l4-boot" `
  --app "$RUN\l4-app" `
  --public-config "<公开网络/CA配置JSON>" `
  --time-signer "<签名授时公钥JSON>" `
  --factory-plan "<工厂保护配置计划JSON>" `
  --output "$RUN\l4-review"
```
- 可选参数：仅需变更 Broker IPv4 时附加 `--allow-endpoint-change`；需清空命令日志页（`0x1F800..0x20000`）以重置 `taint` 时附加 `--clear-command-journal`。
- 打开 `$RUN\l4-review\review.json`，记下 `targetSha256`。

### 第 3 步：执行受控解保护、整片重建与重设保护
```powershell
$TARGET_SHA = "<填入 $RUN\l4-review\review.json 中的 targetSha256>"

py -3 jagonzn-device-sdk\at32\tools\layout4_native_install.py `
  --review-dir "$RUN\l4-review" `
  --old-secret "<上次安装封存的旧sLib密码DPAPI>" `
  --previous-read "<上次读回的设备UID与探针JSON>" `
  --boot "$RUN\l4-boot" `
  --app "$RUN\l4-app" `
  --jlink "$JLINK" `
  --expected-sha "$TARGET_SHA" `
  --execute `
  --lock-idle `
  --output "$RUN\l4-install"
```
- 脚本自动执行：以通用 `Cortex-M4` 校验当前保护态 → 解除旧 sLib 与低级 FAP（触发主存整片擦除）→ 核对芯片 UID → 逐页写入目标并整片 128KB 读回校验 → 写入新 sLib 密码/页范围及低级 FAP 选项字节。

### 第 4 步：物理断电冷启动生效（必须严格按顺序）
1. 看到输出 `整片读回与sLib核验完成；低级读保护等待完整断电后核验` 后，**先拔掉 J-Link SWD 排线**；
2. **完全断开网口板 12V 电源，等待 3～5 秒**；
3. **重新接通 12V 电源**；
4. 等待约 10～30 秒，直接在安智云控制台验证设备自主上线、属性更新及 `readDoorState` / `readFirmwareVersion` / `readRelockDelay` 成功。

---

## 5. 流程 C：嵌入式工程师日常快速开发（Keil uVision5 / J-Flash 直接烧录）

如果嵌入式工程师将 `jagonzn-device-sdk/at32/src/` 集成到 Keil uVision5 工程中进行日常改代码、设断点与单步调试，建议跳过 8KB Bootloader 验签流程，直接单镜像调试：

1. **清除旧读保护（若板子开启过 FAP/sLib）**：使用 SEGGER **J-Link Commander** 连接目标执行解锁擦片，将芯片恢复为空白无保护态；
2. **调整 Keil 工程链接地址**：
   - `Options for Target → Target`：将 `IROM1` 设为起始 `0x08000000`、大小 `0x20000`（128KB，应用代码不再从 `0x08002000` 起步，工程内不加入 `jagonzn_boot_main.c`）；
   - `C/C++`：选用 **ARM Compiler 5.06u6 b750**，勾选 `C99 Mode`，设置 `-Ospace --split_sections`，`Target` 勾选 `Use MicroLIB`，并定义 `-DTL_DOOR_CLOSED_LEVEL=1`；
   - 注意在 `jagonzn_board_main.c` 或启动代码里核对 `SCB->VTOR = 0x08000000`。
3. **配置 J-Link 下载算法**：
   - `Options for Target → Debug`：选择 `J-Link / J-TRACE Cortex`，点击 `Settings → Debug` 选择 `SW` 端口；
   - `Flash Download`：添加 `ArteryTek AT32F415 128kB Flash` 算法，勾选 `Reset and Run`。
4. **一键编译烧录**：
   - 在 Keil uVision5 中按 **Build (F7)** 生成 `.axf` / `.hex`，再按 **Download (F8)** 烧录运行；
   - 或打开 SEGGER **J-Flash**，新建 `AT32F415CBT7` 工程，拖入 `.hex` 文件后按 **F7（Production Programming）** 直接烧录。

---

## 6. Windows 烧录常见问题与避坑指南

| 常见现象 | 根因说明 | 正确处理方式 |
| --- | --- | --- |
| 脚本直接报错：`必须使用新的Git忽略目录` | `--output` 指向的目录已存在，或不在 `.gitignore` 忽略范围内 | 每次运行换一个全新的 `logs\...` 子目录名 |
| 用 Keil 只往 `0x08002000` 烧了 App，板子不运行 | 前 8KB 是本项目 Bootloader（`jagonzn_boot_main.c`），开机必校 `0x0801E800` 元数据与整份 App 的 SHA-256，不匹配则停在看门狗死循环 | 保留 Bootloader 时必须走流程 A/B 同步更新元数据页；日常单步调试走流程 C，将 App 起始地址改为 `0x08000000` |
| 连接保护板时 Flash 被意外整片擦空 | 在低级 FAP 开启状态下直接选择了 AT32 专用设备名连接 J-Link，其 `InitTarget()` 脚本会隐式触发解锁擦片 | 读保护状态一律先用通用 `Cortex-M4`；保护板重刷统一走流程 B 的 `layout4_native_install.py` |
| 写完 sLib/FAP 后在线读寄存器发现 CPU 处于 `Lockup` | 修改选项字节后未拔掉 SWD 且未做完整断电冷启动（POR） | **先拔掉 SWD 线，再彻底断开 12V 电源重新上电**，不要靠软复位验收 |
| sLib 密码写错一次后连续报 `SLIB_PWD_ERR` | AT32F415 参考手册规定 `SLIB_MISC_STS` 置位后在下一次复位前拒绝再写口令 | 先执行一次通用 `Cortex-M4` 系统复位清除错误位，确认口令后再重试 |
| `prepare_layout4_snapshot.py` 报 `ModuleNotFoundError: cryptography` | Windows Python 环境尚未安装加密依赖包 | 执行 `py -3 -m pip install -r jagonzn-device-sdk\at32\tools\requirements-bootstrap.txt` |
