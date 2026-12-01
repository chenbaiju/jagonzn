# JG-M01 原 AT32 工程与实验固件

> **2026-12-01 归档迁移说明**：AT32 与 JT808 源码及配套文档已统一归档至 `jagonzn` 仓库 `jagonzn-device-sdk/{at32,jt808,docs}`，源码文件统一采用 `jagonzn_*.{h,c}` 命名，后续由安智云（`jagonzn-service`）承接全部平台后端能力。

> 2026-10-13 单仓整合：源码、测试和构建工具均位于主仓 `jagonzn-device-sdk/at32/`。以下命令在主仓根运行；不需要组装第二仓库。依赖按锁定摘要准备，输出选择受 Git 忽略的新目录。历史硬件和服务器回执不授予新候选资格。

本目录承载原 AT32F415CBT7 工程的前置检查工具和原板TLS/MQTT实验适配。固件评估、设计裁决与验收结果统一登记到 [JG-M01 记录](../docs/JG_M01.md)，平台协议引用 设备接入指南（安智云（jagonzn-service）平台 `docs/device-integration/DEVICE_INTEGRATION_GUIDE.md`）。

## Windows 单仓接续入口

此前正常新板统一写入Boot11／应用19，整片校验、温度、网络与三查询通过。OPEN两轮成功、唯一REMOTE入库，计数8→9→10；CLOSE两轮仍超时，耐久UNKNOWN。原始RX环采集证明关锁窗口仅有正常心跳，未见关锁回执；此前把平台ACK判成关锁A2的结论已纠正。上轮结束恢复资格2060和5秒延时，7条来源保留；本轮冷启动只读复核已在phase1／资格0，等待RAM配置，本机API未监听。应用19仅增加正A2条件终态映射，未修复实物主动关锁；详见[JG-M01应用19实测](../docs/JG_M01.md#closelock-a2rt_ok-回报修正与应用19实测)。

2026-10-20已按明确摘要授权写入MQTT属性快照候选（Boot11保留，应用SHA256 `a6c698055c0a6bf576122d6c44d9420f7c46fd161efed18c8ac4b05f914c0fb8`），整片校验及受控启动通过。实物连续7条四字段快照与28个属性历史点、reported影子逐项匹配，间隔约31秒；本轮无平台动作命令，全部报警及下行能力不因此扩大验收。详见[上下行差异与开发测试计划](../docs/JG_M01_CAPABILITY_GAPS_AND_PLAN.md#2026-10-20-候选烧录与平台四字段闭环)。

2026-10-20后续R02-C候选已获授权安装并完成v5单页来源迁移、1.1.0平台绑定及受控置备。四项心跳属性/历史/影子、校时后的实板防拆属性/事件及ACTIVE告警闭环通过，修复了规则校验未读取升级冻结模型的问题；未自动清警或开锁，后续实板确认/人工清除/再次发生和离线防拆原ID/原时间补报已通过；Console展示已修复核对，台架失联延迟已按连接事实解释；跨重启及其他未验能力继续开放。详见[本片回执](../docs/JG_M01_CAPABILITY_GAPS_AND_PLAN.md#当前执行清单2026-10-20)。

上下行差异、复核证据、R01～R06开发任务、测试任务及验收状态统一维护在[JG-M01上下行差异与开发测试计划](../docs/JG_M01_CAPABILITY_GAPS_AND_PLAN.md)。

负责人要求 **JG_M01登记的全部功能完成开发和软件验证后，统一烧录、集中实物测试**，本轮另直接要求烧录应用19复验。应用19由Keil内ARMCC5.06u6 build750构建，ROM余216字节、静态RAM余616字节；原发热板保持断开。应用18网络恢复、离线补报和告警的历史资格保留，19只认领本轮实际验证。锁控断电默认2023日期形成的新隔离来源保留，授时后可信新来源正常入库。配置耐久、异常重启原因、栈峰值、T04主动关锁及其他未验项继续开放；锁控／BLE暂缓，不恢复出厂、不提交／推送。

源码与测试/构建工具统一位于主仓 `jagonzn-device-sdk/at32`。在主仓根运行宿主入口（Windows Python需`cryptography`，WSL需GCC及Python3，BearSSL先按锁文件固定并构建宿主库）：

```powershell
py -3 jagonzn-device-sdk/at32/tools/test_host.py `
  --bearssl .private/at32-toolchain/bearssl `
  --output .private/at32-validation/host-new
```

入口用当前公开C源码、ASan/UBSan与新的合成证书覆盖TLS、MQTT、门磁、命令、上行及UART；不启动平台、不访问探针或派发开锁。输出必须是受Git忽略的新目录，失败保留原日志。ARM 构建直接使用当前主仓；构建器从参考目录仅重新编译芯片/启动/WCH驱动，使用安智云（jagonzn-service）新板级适配，不带入旧业务源码或任何历史对象；例：

```powershell
py -3 jagonzn-device-sdk/at32/tools/build_test_candidate.py `
  --reference-project '<参考芯片源码所在项目目录>' `
  --bearssl '<固定BearSSL根>' --arm-bin '<ARMCC5u6/build750的bin目录>' `
  --boot-package '<已验证v2 Boot候选目录>' --door-closed-level 1 --compact-code --multifile `
  --output '<受Git忽略的新候选目录>'
```

新构建必须显式指定门磁关门电平（0或1），本实物关门选择1。应用15／16／17必须绑定Boot11的精确共享ABI，不能沿用Boot10；历史应用17使用四单元O2配方；当前显式`--compact-code`采用七单元测量配方（五个O2、AES CT/i31乘加为O1，其余O3），逐单元选项入回执。可显式`--multifile`与Boot绑定联合编译，组合单元沿用同一ABI/板型宏；Boot绑定构建的单次临时转换缓存为1，9条耐久队列与3消息批次不变。应用17通过UUID编解码复用，将应用16的ROM减少332字节；Boot／应用／静态RAM为8,160／65,196／32,144字节，余32／340／624字节，含原8KB栈，栈峰值未验；后续新增必须重新核容量。省略`--boot-package`仍使用旧54KB硬限额。以上为离线入口，不执行探针、复位或开锁。启动首个可信门态仅建立属性基线，详见[门磁修正](../docs/JG_M01.md#门磁极性与启动门态修正)。

11的只读UART元数据由构建回执中`tl_board_uart`符号确定地址；不继承09或07地址。固件不发UART开锁/心跳/ACK，也不运行旧配置或升级处理器；没有心跳帧不能认定锁控板没有发生。`tl_client_set_door_reader`在命令解析时核对新的消抖来源，避免TLS收包后使用过期门态；同ID重试仍返回首次结果。11不能直接使用仅支持07/09的RAM恢复配置。

新增`jagonzn_lock_control.c`为共用操作编码/单飞执行组件，覆盖13种UART操作；C01门磁与C14版本诊断另由来源层提供。协议资格、允许回锁范围和声音集合必须来自已核验板端合同。宿主测试中的合成资格不用于实物。副作用计划在发送前要求持久登记成功，相同ID不再写串口；超时或部分发送结果未知时保留占用，A2 ACK不作为动作成功。整机持久登记、平台命令接线及PC维护工具已形成软件候选；非OPEN正确回执只结束接收阶段，不生成SUCCESS，负回执/部分发送/实际超时仍占用。软件结果不能认领实物资格。心跳解析新增BLE版本/MAC及Path6/7告警转换，不自行生成解除报告。

## 运行

使用 Python 3.10 或以上版本，无第三方依赖。在平台仓库根运行：

```powershell
python jagonzn-device-sdk/at32/tools/baseline.py `
  --source-root 'D:\MQTT\project\AT32415_ZN_DM08_PRO\AT32415_ZN_DM08_PRO' `
  --report 'D:\jagonzn\logs\smart-lock-review\baseline.json'
```

报告必须使用原工程目录之外的新文件路径，不覆盖已有回执。若 ARMCC 不在 PATH，可用 `--armcc '实际路径\armcc.exe'` 显式指定；工具只调用其 `--vsn` 查询版本，不执行构建或工程后置命令。存在多个目标时用 `--target '目标名称'` 选择。

退出码 `0` 仅表示工具支持范围内的来源前置检查通过；`2` 表示阻断或输入无法解释。对于可完成的检查，报告记录阻断代码：`PROJECT_SOURCES_MISSING`、`LINKER_LAYOUT_CONFLICT`、`HISTORICAL_HEX_BIN_DIFFER`、`DECLARED_COMPILER_UNAVAILABLE`。无法解释路径、布局或损坏的 HEX 时退出 `2`，不生成部分报告，不回显原源码或潜在敏感异常。

## 检查与资格边界

- 绑定唯一的 `ZN-DM08-IV.uvprojx`、选中目标显式文件及树内 C/C++、头文件、汇编输入的相对路径和 SHA-256；排除 `_build`、`Listings`、`BIN` 下的生成源码。拒绝跨来源根引用，前后复查输入清单与摘要。
- 限定已审查的 AT32F415CBT7 与 ARMCC 5.06 update 6 build 750 声明；核对芯片宏、Flash 头文件条件分支、五个区域容量/顺序及工程应用链接区。有限表达式解释器遇未知语法拒绝，不替代编译器预处理或真实链接。
- 逐条核验历史 Intel HEX 校验和、结束记录、地址连续性与应用范围，并比较裸 BIN 的实际字节；分别绑定两制品摘要，复查审查期间未变。封装升级包、AXF/map 和 Bootloader 不由该工具认领。
- 输出编译器版本匹配情况、历史镜像大小、源码应用区余量与阻断列表。匹配版本不能证明许可证、DFP、所有构建选项或真实复建成功；来源摘要不是可复现构建证明。

`sourcePreflightPassed` 即使为真，`firmwareRebuilt`、`hardwareQualified`、`flashExecuted`、`releaseQualified` 始终为假。工具不确认实物芯片/布局，不选择新布局，不读取设备凭据，不连接设备、烧录或执行开锁。原板能否承载平台安全与可靠性合同须按专属记录继续独立评估。

## 验证工具

```powershell
python -m unittest discover -s jagonzn-device-sdk/at32/tests -v
```

测试使用临时合成工程及版本查询替身，覆盖越界引用、布局冲突、缺源文件、损坏/重复/缺口 HEX、不同 BIN、错误编译器版本、审查期间输入变化及报告写入边界。测试通过不等于原工程复建或 JG-M01 真机验收。

## 历史候选比较

```powershell
python jagonzn-device-sdk/at32/tools/artifact_compare.py `
  --source-root 'D:\MQTT\project\AT32415_ZN_DM08_PRO\AT32415_ZN_DM08_PRO' `
  --inspect-legacy-package `
  --report 'D:\jagonzn\logs\smart-lock-review\artifact-candidates.json'
```

使用新报告路径。工具核验本历史候选的 ELF32 小端 ARM 单一应用 LOAD 段、HEX 和 BIN 的字节一致性，以 map 的 `i.main/main.o` 输入区间定位差异，核对当前源码中的 `COMPILE_TIME/__DATE__/__TIME__` 静态接线。额外代码差异、无来源证据、损坏或不支持的输入不认领时间字面量解释；即使差异仅为时间字符串，应用摘要仍分别保留。

默认不审查封装包；显式加 `--inspect-legacy-package` 才使用可选 `cryptography` 依赖，在进程内读取原源码密钥并解密旧 AES-256-ECB 包，检查尾部长度/标记及 CRC。工具不联网安装依赖，不保存密钥或解密固件，不输出非日期/时间的差异原字节。缺少可选依赖时该模式退出 `2`；测试中的封装相关用例也会明确跳过。本次本机环境的29项工具测试无跳过。

退出 `0` 表示受支持范围的静态审计完成，`2` 表示无法解释或制品差异未满足；`baselineIssues` 继续保留布局/编译器阻断。`staticAuditComplete` 不等于 `sourcePreflightPassed`，两者都不赋予复建、实物、烧录或发布资格。ELF 的 `segmentMemoryBytes` 是段表原始字段，不能当作设备RAM用量；map和源码对应只是静态证据，不证明当前源码实际产生该镜像。包尾填充/保留字段、签名、恢复与实物对应仍未验收。

## 原工具链安装前置

负责人于2026-10-08确认本机尚未安装 Keil。官方入口：[Keil MDK 安装申请](https://www.keil.com/demo/eval/arm.htm)、[历史版本下载](https://www.keil.com/download/product/)、[Arm Compiler 5 下载目录](https://developer.arm.com/downloads/view/ACOMP5)。Arm下载目录依赖JavaScript；官方产品目录将ACOMP5标记为Login to Download，需要用户登录后选择版本。本轮未核实build 750的实际下载权限及Windows文件条目。旧版本页要求有效PSN/LIC才能查看可用历史版本；不把当前安装包默认编译器当作原编译器。

原工程需要 **ARMCC 5.06 update 6 build 750**、**ArteryTek.AT32F415_DFP 2.1.8**。实际目录和 `armcc --vsn` 须由基线工具核验。DFP入口在[AT32F415官方页面](https://atkap.arterytek.com/en/product/AT32F415.jsp)的Pack/Keil 5，目标文件为`ArteryTek.AT32F415_DFP.2.1.8.pack`；获取匹配版本或采用新版的影响须分别登记。页面的BSP版本、Keil插件总版本和芯片DFP版本分别核对。官方[MDK Lite限额](https://www.keil.com/demo/limits.asp?bhcp=1)为32KB，当前48,056字节应用超过该限额，完整复建还需适用许可；不因仅能查询版本就认领编译可用。

负责人随后提供实际目录`D:\Users\Administrator\AppData\Local\Keil_v5`，本轮确认µVision5.43.1及Compiler6.24，安装树未找到armcc.exe。按负责人裁决的方案A已从官方旧版AddOn取得DFP2.1.8，文件位于本机`D:\jagonzn\logs\smart-lock-review\toolchain\ArteryTek.AT32F415_DFP.2.1.8.pack`；负责人通过File→Import导入后，配置包根中的`ArteryTek\AT32F415_DFP\2.1.8`目录及器件`-AT32F415CBT7`已核对，58个安装文件与下载包摘要一致。负责人已确认Error #550消失，匹配u6已核对并准备Keil下副本，负责人已完成µVision登记，Plus界面许可类型已确认，2f隔离完整复建已实际验证匹配u6构建许可，文件安装不等于构建成功。安装状态、官方来源与摘要维护在[JG-M01记录](../docs/JG_M01.md)。补装Compiler5时可使用Keil根下`ARM\ARMCC_506u6_b750`作为独立目录，再按[官方AN267](https://www.keil.com/appnotes/files/apnt_267_v1.2.pdf)通过µVision的编译器版本列表登记；匹配u6已安装，负责人已确认完成Compiler5界面登记（助手未独立界面复核），原工程不切换到Compiler6，不运行后置钩子或修改原文件。

负责人另装`D:\Program Files (x86)\ARM_Compiler_5.06u7`，独立`bin\armcc.exe --vsn`实测为update7/build960并报C9555E许可错误，与原u6/build750不匹配；负责人已裁决保留u7并继续取得u6，不切换原基线，Keil许可及注册未核验，不将此安装视为原工具链可用。后续裁决和回执仍见[JG-M01记录](../docs/JG_M01.md)。

当前匹配版本入口为`D:\Users\Administrator\AppData\Local\Keil_v5\ARM\ARMCC_506u6_b750\bin\armcc.exe`，689文件副本已校验，版本查询退出0；可显式传给`--armcc`，不需修改原工程或PATH。µVision登记按AN267选择其根目录`ARMCC_506u6_b750`，不要选择bin。本次原板前置仍因布局冲突退出2，当前工程已按F5裁决另立候选并完成只读复审；不运行原工程构建/后置钩子或烧录。

## 已裁决的54KB隔离候选

负责人已选择保留54KB布局，仅修正隔离副本。当前本机候选位于`D:\jagonzn\logs\smart-lock-review\candidates\jg-m01-54k-01\source`，原工程不变；候选的项目OCR_RVCT4和现有scatter副本均限制应用为0x08002000起0xD800字节，结束于0x0800F800。用上述baseline入口将`--source-root`改为该副本并使用新的报告路径、显式匹配`--armcc`，即可复核静态前置。

本片静态预检已通过，历史48,056字节应用在限额内；未重新生成scatter或编译/链接固件，现有BIN/AXF属于原历史复制制品。Plus界面许可类型已确认；实际完整构建许可、链接拒绝、TLS/恢复及烧录另验。来源绑定、两文件差异及原件1187文件未变的回执统一见[JG-M01记录](../docs/JG_M01.md)，复制目录与原Flash备份不提交Git。
## 隔离复建结果

JG-M01-BASELINE-2f已按负责人授权完成。独立工作副本位于`D:\jagonzn\logs\smart-lock-review\candidates\jg-m01-54k-build-01\source`；已修复Keil基础目录和u6注册路径，匹配u6/build750全量复建0错误、2条旧源码警告。新scatter实际限制54KB，ROM48056字节、静态RAM16800字节；AXF/HEX/BIN一致，实物应用差异只有编译日期/时间7字节，额外8KB只读反例被链接器拒绝。原工程和2e副本1187文件未变；该2f新包仍为旧业务功能；后续07实验候选已完成TLS/MQTT适配、实物应用试写/读回和本机属性入库，恢复与栈峰值未验。详细结果与下一步统一见[JG-M01回执](../docs/JG_M01.md)。

## 原板TLS/MQTT台架候选

`jagonzn-device-sdk/at32/src`实现精简TLS profile、有界MQTT编码/拆帧、单QoS1在途上报、断线保留业务ID和原负载，以及JG-M01原板CH395 UART入口。依赖锁文件（`jagonzn-device-sdk/at32/dependencies.lock.json`）固定BearSSL官方提交和原54KB/32KB布局。当前09已按本轮授权烧录并完成应用/保护区域读回，原板网络上线及只读门磁诊断正向通过；GPIO读数的真实门磁含义尚待确认。锁控、生产凭据持久存储和OTA另验；配置、可信UTC和随机种子经台架写入RAM，每次复位重新置备，密钥不进入固件或Git。

在平台根运行以下构建，输出必须使用新的忽略目录；基线工程必须是已完成2f的隔离工作副本，不能指向未修正的原110KB工程。依赖先从锁文件的官方Git来源取得并检出固定提交，不自动下载或切换版本：

```powershell
python jagonzn-device-sdk/at32/tools/build_test_candidate.py `
  --baseline-project 'D:\jagonzn\logs\smart-lock-review\candidates\jg-m01-54k-build-01\source\AT32F4xx\1.ZN-DM08\1.ZN-DM08-IV' `
  --bearssl 'D:\jagonzn\logs\smart-lock-review\toolchain\bearssl-head' `
  --arm-bin 'D:\Users\Administrator\AppData\Local\Keil_v5\ARM\ARMCC_506u6_b750\bin' `
  --door-closed-level 0 `
  --output 'D:\jagonzn\logs\smart-lock-review\candidates\jg-m01-mqtt-new'
```

工具新编译固定TLS依赖和SDK/板级适配单元，复用已实际复建的其余基线对象，关闭旧定时锁控与唤醒调用，使用基线真实54KB scatter重新链接。输出BIN/HEX/AXF及map，校验三种镜像一致、静态容量并登记来源/对象/制品摘要和RAM诊断符号，不连接调试器。07候选Flash49,096、静态RAM21,488字节，原试写/完整读回和TLS/MQTT回执保留；当前09候选Flash52,456、静态RAM25,048字节，构建及授权烧录/原板诊断正向通过，运行峰值和物理来源资格另验。详细回执与剩余项目只在JG-M01记录维护。

`jagonzn-device-sdk/at32/tools/verify_test_flash.py`接受`--before`/`--after`两份完整128KB主Flash读回、`--application`当前候选BIN和新的`--report`路径；核验应用向量/54KB容量、目标应用逐字节一致及Bootloader/记录/配置/升级缓存/尾部均未变，报告仅含摘要/结果。该工具只读文件，不访问探针，也不认领恢复演练、其他板备份或平台资格。

`jagonzn-device-sdk/at32/tests`中`mqtt_vectors.c`为GCC报文向量，`tls_host.c`和`tls_host_cases.py`使用固定profile做真实TLS六项正反例，`client_host.c`和`client_host_cases.py`验证正常认证、拒绝及丢PUBACK重连，`tls_bridge_cases.py`验证临时入口的字节转发和来源拒绝。宿主测试须显式禁用BearSSL的所有自动随机源并注入OS随机字节，否则缺随机源反例可能被RDRAND掩盖；证书夹具含私钥，只生成到忽略目录。主机/合成Broker测试不能替代平台认证、ACL、数据入库或原板握手/运行峰值。

`jagonzn-device-sdk/at32/tools/local_tls_bridge.py`只用于本机台架：指定私网地址和单个来源IP，以EC证书提供限定TLS1.2套件，转发到回环Broker，保留原平台认证/ACL和计量。必须提供`--bind`、`--allow-ip`、`--cert`和`--key`，可用`--port`与`--broker-port`指定端口；没有默认全网监听，也不打印MQTT报文。该入口不是正式公司服务器或EMQX原生TLS部署。

BOARD-5b当时实物使用独立身份`JG-M01 09原板只读诊断`（`jg_m01_board09_test`），不覆盖原`jg_m01_test_01`。当时8081后端及数据库/Kafka/Redis/Broker使用隔离测试环境，8080由IDEA使用；后续手动测试已转8080，见文末，专用platform_uplink_cases.py入口仍默认8081且拒绝8080；TLS入口18884只接受原板本轮DHCP地址，不能沿用旧地址扩大白名单。正常API已核验三条`online=true`历史及两条C01成功回复。当前应用BIN保留在本机忽略目录`logs/smart-lock-review/candidates/jg-m01-door-09/test-mqtt.bin`，不是OTA封装包；09的700字节RAM配置地址由其map确定为`0x20000128`，复位后须重新置备，不能使用07的恢复工具。环境及回执见[JG-M01原板诊断](../docs/JG_M01.md#JG-M01-BOARD-5b%2009烧录与原板诊断)。

当前构建器另将SRAM末尾64字节保留为跨热复位诊断区（UNINIT），记录无秘密的调用位置与异常标志；不写Flash、不关闭看门狗。07已完成退出探针后的两次TLS链路中断自动重连及继续入库；物理网线故障和掉电自主置备仍未验，07后续也曾等待RAM且原因未定，不把加入诊断描述为已修复其原因。末尾诊断区在一次通用Cortex-M4读取中失败，跨Bootloader复位保留尚未证明；电脑辅助恢复回执仍仅适用于07，当前接续顺序见JG-M01记录。

### JG-M01上行转换（5a）

`jagonzn-device-sdk/at32/src/jagonzn_lock_uplink.h`提供已消抖逻辑门状态和16字节CRC8记录两个入口，输出属性与门磁/开锁/两类告警事件。调用方提供来源UUIDv7、已绑定modelVersion和可选字段有效性；同一门磁/记录以同一来源ID、UTC和状态归并。返回0表示未产生新消息、正数为消息数、负数为拒绝；未知UTC须保留原输入等待处理。缓存最多8项，满时明确背压，不能用于无界生产流或声称掉电去重。

调用方保存`tl_lock_batch`，逐条交给`tl_client_submit_lock`：1表示已复制、0表示单在途忙、-1表示拒绝。等待`reports_acked`增加再提交下一条；重连期间客户端保留原编码。Broker PUBACK不等于平台业务入库。ID回调可使用`tl_client_next_id`，须先初始化台架客户端并正常轮询更新时间。09原板PB3仅提供C01诊断，GPIO/UART尚未调用业务上行转换入口；硬件来源与完整业务资源组合另验。

在平台根运行低层用例（Windows需要WSL GCC；Linux直接使用GCC）：

```powershell
python jagonzn-device-sdk/at32/tests/lock_uplink_cases.py --output logs/smart-lock-review/uplink-5a
```

该入口编译实际转换器并启用地址/未定义行为检查，输出合成测试回执，不接触平台或实物。`client_host.c`增加可选`lock`模式，`client_host_cases.py`增加业务顺序投递和丢PUBACK重连场景；沿用原合成证书夹具和固定BearSSL宿主库，构建时同时链接`jagonzn_lock_uplink.c`。详细通过范围和下一步统一见[JG-M01记录](../docs/JG_M01.md#JG-M01-UPLINK-5a%20上行转换)。

### JG-M01模型与平台历史（5b）

业务模型（`jagonzn-device-sdk/at32/models/jg_m01_uplink.json`）包含原online、五个业务属性和四类事件；C01命令由独立诊断定义合并发布。
平台验证入口（`jagonzn-device-sdk/at32/tests/platform_uplink_cases.py`）只支持Windows DPAPI+WSL，要求已登录的本机账号会话、既有固定BearSSL宿主库和独立EC证书；不自动下载依赖、不修改已有发布模型，也不连接探针。
工具使用独立宿主测试身份，通过正常API发布模型/创建设备并保存DPAPI保护的一机一密；宿主驱动（`jagonzn-device-sdk/at32/tests/platform_uplink_host.c`）编译实际转换器及TLS/MQTT客户端，显式置备时间和随机源。它发送合成记录后精确重放原输出，通过正常API严格核对属性历史、事件列表/详情与影子。PUBACK只计Broker确认，API判据不满足仍返回失败。

参数`--session`指定已有Windows用户DPAPI会话JSON（accessToken/expiresAt/cookie），`--state-dir`指定该测试身份的持久回执/保护凭据目录；`--output`必须是新的忽略目录。`--bridge-bind`是开发机实际WSL网关地址，`--allow-ip`是本轮WSL实际来源，仅该地址可用；启动前重新核对，不能复制旧DHCP值当事实。证书链、主机名及有效期验证保持开启，退出时只停止本轮创建的TLS入口。`--api-base`默认回环8081且拒绝8080，`--broker-port`默认1884；Broker认证/ACL/回调与后端必须对应，独立后端使用独立Kafka消费环境。当前仍为本机台架兼容模式，不能用于正式公司部署。

在平台根运行，尖括号内容须替换为本机真实输入；已有身份在相同state-dir复用，不自动清空历史或轮换凭据：

```powershell
python jagonzn-device-sdk/at32/tests/platform_uplink_cases.py `
  --session '<已有本机会话.dpapi>' --state-dir '<忽略目录内的测试身份回执>' `
  --output '<新的忽略输出目录>' --bearssl '<固定提交且已构建的BearSSL根目录>' `
  --cert '<EC服务端证书.pem>' --key '<私钥.pem>' --ca '<CA证书.der>' `
  --project '<受权项目UUID>' --project-key '<项目Key>' `
  --bridge-bind '<开发机WSL网关IP>' --allow-ip '<WSL来源IP>' --hostname '<证书主机名>' `
  --api-base 'http://127.0.0.1:8081' --broker-port 1884
```

`--type-key`和`--device-key`默认分别为`jg_m01_uplink_lab`、`jg_m01_uplink_host`，不得改成实物锁当前身份。首次模型发布、设备和凭据写入会消耗正常额度；已有历史保留，工具按本轮发生时间窗口核验。当前P04/P05范围0～1是5c恢复阈值的控制面要求，转换器仍只生成发生1。已有5b发布模型若范围为1，须显式提供新的专用type/device和state-dir，不修改已发布版本。静态判读器回归：`python -m unittest discover -s jagonzn-device-sdk/at32/tests -p test_platform_uplink_cases.py -v`。
5b本机历史验证及5c宿主告警实例已通过，模型绑定、失败及成功证据统一见[JG-M01回执](../docs/JG_M01.md#JG-M01-ALARM-5c%20告警实例与人工清除)。5c入口（`jagonzn-device-sdk/at32/tests/platform_alarm_cases.py`）沿用上述必填参数，另用`--postgres`指定只读核对通知前置的容器、`--database`指定后端实际数据库（省略时取容器POSTGRES_DB）；使用独立测试身份和新的输出目录。原板07仍只上报online；宿主证据不能赋予板级发生、生产可靠队列或真实告警资格。

### C01只读诊断与原板门磁入口

`jagonzn-device-sdk/at32/src/jagonzn_command.h`提供有界解析；09历史回执为8条RAM缓存，新v2为16条并以20秒时间下界回收，旧ID不重新采样。客户端（`jagonzn-device-sdk/at32/src/jagonzn_client.h`）初始化后显式调用`tl_client_enable_door_diagnostic`，用`tl_client_set_door_state(known, doorOpen)`更新可信来源；未知状态返回FAILED/STATE_UNAVAILABLE。同ID沿用首次结果，重连不清缓存，复位后不保留；缓存满时拒绝，不淘汰已接受命令。只读诊断没有锁控或UART动作。

独立诊断模型（`jagonzn-device-sdk/at32/models/jg_m01_diagnostic.json`）定义封闭空input和`doorOpen`布尔output，timeoutSeconds=10。平台入口（`jagonzn-device-sdk/at32/tests/platform_command_cases.py`）沿用5b参数，另要求`--broker-credential`为Windows用户DPAPI保护的publisher密钥JSON（api_key/api_secret），仅用于服务器设备/配置命名空间中的同ID精确重试；正常新命令仍由平台API派发。默认使用独立`jg_m01_command_lab`/`jg_m01_command_host`身份；原模型不变，已有发布定义按JSON结构比较。后端、Broker、Kafka、Redis及测试会话需隔离，当前完整环境绑定见JG-M01回执。

Windows/WSL低层测试入口（每次使用新输出目录）：

```powershell
python jagonzn-device-sdk/at32/tests/command_cases.py --output logs/smart-lock-review/command-new
python jagonzn-device-sdk/at32/tests/door_cases.py --output logs/smart-lock-review/door-new
```

7组命令向量、2组实际TLS交互及正常API开/关/未知三命令已通过；TLS测试（`jagonzn-device-sdk/at32/tests/command_client_cases.py`）需已构建的实际client_host及合成证书夹具，不能直接用其结果认领原板。`jagonzn-device-sdk/at32/src/jagonzn_door.h`对明确极性的GPIO电平进行1秒稳定采样，间隔超过20ms在下一次采样重新进入未知；6组消抖向量通过。09原板入口读取PB3，按原LXS/FDS选择极性，旧门磁函数包含复位按键副作用而未恢复调用；当前不生成业务上行。BOARD-5b-1已完成授权烧录/读回、复位初始未知与两条C01正向命令；实际门磁接口、真实开/关对照及负载采样空洞仍待验，不能把未接传感器时的上拉值当实际开门。UART可靠发生身份、持久队列及F3/F4另验。

### F6-A电脑辅助恢复

`jagonzn-device-sdk/at32/tools/local_ram_recovery.py`默认07；显式`--candidate 09`选择独立的52,456字节/SHA-256及RAM地址0x20000128，不能把07地址0x20000110用于09。先校验本地候选，活动绑定TCP存在时普通启动不碰探针；断线后及每次恢复前核对实物应用完整摘要。电脑、原配J-Link和锁具正常供电/网线保持连接；程序每15秒检查绑定TCP连接，断开且明确等待配置、CPU运行时才使用Windows用户DPAPI凭据、新UTC和OS随机种子写RAM。固件、探针、电压不匹配或读取失败均拒绝置备；单次调用15秒超时，连续三次失败停止，一小时最多三次置备且跨进程保留原状态目录历史。停止后须查明原因并确认外部条件已修复，不通过换目录或重启清零守卫。

参数显式提供`--jlink`、`--binary`、`--credential`、`--identity`、`--anchor`、`--state-dir`、`--probe-serial`、`--broker-ip`和`--device-ip`，可选`--port`和不小于10秒的`--interval`。普通启动不复位，仅明确测试时使用`--exercise-reset`复位一次。状态目录写入`stop.request`可在当前调用结束后正常停止。使用其他调试工具前先停止辅助程序。当前电脑的启动/停止入口在忽略目录`logs/smart-lock-review/start-recovery-assist.ps1`及`stop-recovery-assist.ps1`，未安装开机任务；电脑重启后须恢复测试服务并重启程序。

07历史受控复位约4秒置备、约9秒上线的回执保留原候选资格；09辅助及供电修复后接续见[JG-M01手动测试](../docs/JG_M01.md#JG-M01-MANUAL-1%20手动测试与持续监测)。当前16项恢复边界回归通过，仍不代表锁板离开电脑自主启动。

### 09手动命令与告警监测

手动目录（`jagonzn-device-sdk/at32/models/jg_m01_manual_commands.json`）列出C01～C15。当前仅C01 `readDoorState`已适配，输入`{}`；其余名称标“待适配”，输入封闭空对象，只验证09拒绝响应，不执行开锁或录入密码/卡号。09每次启动最多缓存8个不同命令ID，满后新命令可能超时；不能把15项目录当15项动作实现。

当前本机后端8080、Console3007、严格TLS18884，使用隔离测试库及依赖；旧8081路径材料保留来源，不表示仍使用旧端口。设备详情“命令”页显示说明、输出及失败码；“告警”页默认5秒只读刷新，隐藏/读取中/非首页/卸载暂停。独立后台每15秒读当前状态，进程与结果入口为忽略目录`logs/smart-lock-review/manual-test-09/processes.json`、`monitor-process.json`、`monitor-status.json`。09真实UART告警上行尚未实现，无告警不能认作硬件通过；具体身份、环境与剩余验收只在JG-M01权威记录维护。

当前公开`jagonzn_board_port`及`jagonzn_lock_runtime`已替换旧业务接口，完整下行命令/来源队列接入当前安智云（jagonzn-service） TLS。`--core-budget`和`--diagnostic-budget`只用于容量诊断，后者不生成BIN/HEX；原54KB容量守卫仍保留。`--uart-diagnostics`须与`--storage-diagnostics`同时使用，只在受认证低频运行日志增加固定分类计数（未知命令/方向/长度/校验/Path·Sta、Path8 Sta1/Sta2、Path5及末次元数据），不输出负载或秘密；2026-11-12宿主反例、完整宿主套件和布局4真实ARM链接已通过，未烧录、未接实板，详见[本片回执](../docs/JG_M01_CAPABILITY_GAPS_AND_PLAN.md#2026-11-12-uart未知协议诊断接线dev-r01)。`--door-confirmation`启用JT808式门磁确认：开锁须门关基线后见门磁变开，关锁须门开基线后见门磁变关，9秒窗口且事件耐久落盘才完成；门磁确认构建下A2/Path1/旧远程路径不能单独完成OPEN/CLOSE。2026-11-13 clean target、宿主反例及实板open/close SUCCEEDED回执见[本片记录](../docs/JG_M01_CAPABILITY_GAPS_AND_PLAN.md#2026-11-13-门磁确认合同严格实板通过jt808式)。负责人已授权准备新分区方案，`--boot-package`显式绑定v2 Bootloader与共享ABI，完整候选统一审查后才烧录。当前构建与开放项统一见[JG-M01全功能候选](../docs/JG_M01.md#统一全功能候选的开发与集中验收)；原板已写入应用12后异常发热并保持断开；新板已按明确风险接受完成Boot10＋应用13试验烧录、整片核对与受控启动，独立身份已在本机平台上线、三项只读与断线自动恢复通过；后继应用14门磁／实体密码记录已有实测，远程机械动作成功但后台闭环未成；当前应用15及开放资格见本页Windows接续入口。

### v2原生开发包

布局（`jagonzn-device-sdk/at32/layouts/jg_m01_native_v2.json`）采用8KB Boot、64KB应用、50KB压缩缓存和6KB业务/升级元数据，与原布局不兼容。Boot构建器（`jagonzn-device-sdk/at32/tools/build_boot_candidate.py`）仅重新编译锁定来源，导出只读SHA/Flash/CRC/元数据ABI；应用构建器（`jagonzn-device-sdk/at32/tools/build_test_candidate.py`）必须导入同一ABI，制品不能混用。离线包工具（`jagonzn-device-sdk/at32/tools/native_package.py`）核对双备份、制品/ABI/向量，生成完整分区审查镜像、原整片恢复和旧记录/配置导出；输出必须使用新的Git忽略目录。组包工具不连接探针或授权烧录；整包05已按负责人批准在实物执行并整片核验；集中测试修正包08已绑定新鲜业务页并统一更新为实物应用12，门磁极性对照发现差异，完整实物资格仍开放；实际摘要及回执见JG_M01权威条目。

压缩来源（`jagonzn-device-sdk/at32/third_party/puff/provenance.json`）保留zlib许可与修改标记。升级核心（`jagonzn-device-sdk/at32/src/jagonzn_upgrade.h`）区分STAGED/ARMED/INSTALLING/INSTALLED；中断安装或应用损坏进入等待恢复，普通重启不自动重刷。缓存SHA不等同来源授权；负责人选定当前128KB网口采用PC/J-Link辅助升级与恢复；单应用区不登记平台A/B自动OTA，锁控/BLE独立程序深查未找到，按当前回复暂缓升级。

`jagonzn-device-sdk/at32/tools/runtime_config.py`提供新候选700字节网络RAM配置和104字节功能资格编码，时间含毫秒、允许偏差需显式输入，ready保持0。调用方须验证当前候选/设备/凭据/信任锚和页所有权，完成写后核验才最后置位；07/09恢复脚本地址不能用于v2，新候选已接单次DPAPI/持久Commander置备，显式复位后可恢复或变更配置；`jagonzn-device-sdk/at32/tools/native_watch.py`提供显式PC守护，活动TCP跳过探针、仅等待配置时恢复、保留3次/小时历史与失败停止；本轮未启动守护或安装任务。`jagonzn-device-sdk/at32/tools/sealed_user.py`仅在受控进程内为密码/卡构造requestId及密文，由调用方通过正常权限提交命令；不记录明文、不绕过平台鉴权。

统一宿主入口（`jagonzn-device-sdk/at32/tools/test_host.py`）编译实际C源码、严格警告、ASan/UBSan与合成TLS，不访问实物；升级检查入口（`jagonzn-device-sdk/at32/tools/test_upgrade_host.py`）另验证流式解码、逐字节中断及可选`--package`实际离线镜像。完整工具单元测试在双仓库组装视图运行；源码、测试和回执需精确绑定，不把源码目录分离造成的失败记为通过。

### 新候选PC辅助工具

当前只开发和验证工具，不执行探针、复位或Flash操作。以下路径在双仓组装视图均可用；工作区分仓时，公共工具在公开SDK，DPAPI入口保留在私有SDK。

| 工具 | 作用与边界 |
| --- | --- |
| `jagonzn-device-sdk/at32/tools/native_pc_read.py` | 只读新鲜128KB双备份；可选显式候选发现，核Boot/App后读设备身份、运行状态和IP，不读取/输出密钥，不恢复旧UDP接口 |
| `jagonzn-device-sdk/at32/tools/native_uart_diagnostic.py` | 离线分析不超过64KB的UART抓取；最多输出64条帧头/校验及心跳BLE/Path/Sta摘要，不保存任意负载或解释未知协议，不连接J-Link；时间为采集窗口时间 |
| `jagonzn-device-sdk/at32/tools/native_pc_upgrade.py` | 离线migration/update/recover计划，保留四业务页；中断恢复只能同候选/探针 |
| `jagonzn-device-sdk/at32/tools/native_pc_execute.py` | 统一审查后才使用；必须显式批准完整desired摘要和锁/命令空闲，暂停核新鲜双备份、分区/整片读回，不自动复位或重试，失败保留恢复原件 |
| `jagonzn-device-sdk/at32/tools/native_provision.py` | 用当前用户DPAPI、候选map/ABI及显式资格置备；需要明确`--provision`，`--reset`另表示受控复位。大块RAM直写后再取毫秒UTC，ready最后写，慢授时/异常暂停而不自动重试 |
| `jagonzn-device-sdk/at32/tools/native_watch.py` | 显式`--watch`才运行；活动TCP跳过探针，独占状态锁/停止标记，等待未配置且CPU运行才恢复，3次/小时及连续3次失败停止，不自动复位/烧录 |
| `jagonzn-device-sdk/at32/tools/native_confirm.py` | 用已核宿主C转换器重建源消息；正常API确认事件精确ID/来源和属性语义，按代际/序号写36字节邮箱，耐久读回仅释放指定来源。PUBACK、隔离来源、错误版本、重复/不完整历史均不能释放 |

[Commander语法](https://kb.segger.com/J-Link_Commander)及[AT32F41x说明](https://kb.segger.com/ArteryTek_AT32F41x)是探针适配的官方依据；后者说明原生Flash编程会喂看门狗，Flash执行显式选AT32F415CBT7，运行期只读/直接RAM选择Cortex-M4。首次整包写入已逐段及整片实测；中断恢复实物资格仍开放。

日志格式3在984偏移保存耐久拒绝时间下界，收集20秒前非未决OPEN身份；来源格式3在944偏移绑定当前设备密钥域。首次整包迁移已经写入新候选；原09记录/配置在PC保留。当前实物应用15为65512字节、ROM余24字节；后继离线应用16为65528字节、余8字节，尚未烧录；所有后续MCU变更都需重新检查容量，运行栈峰值在统一实物验收中测量。

平台软件验证使用负责人授权创建的独立本机测试账号、FREE额度与专用模型。`tests/platform_uplink_cases.py --full-model`登记全部命令，但只验证合成来源的真实TLS/MQTT入库；`tests/platform_runtime_cases.py`配合`platform_runtime_host.c`用正常API派发15命令，经真实客户端和完整运行层，UART/页存储为合成。不从Broker PUBACK推断历史持久化，也不将宿主命令成功认领为实物动作。当前Windows本机入口需保留`application-local.properties`的ingress配置和Docker回调可达监听；正常后台已重启，原配置及服务秘密以DPAPI保存，详见权威JG_M01的当前验证条目。

Windows J-Link Commander V9.62重定向stdout时可能缓冲不足一页的回执。PC适配器在本次CPUID屏障后发送官方只读`?`帮助以推动输出，持续使用同一会话，不退出重连、不写明文RAM脚本。老探针“无uptime”及帮助中的PowerTrace型号限制不当作失败，真实执行错误仍停止。实物整包05写入、完整读回与RAM置备已通过。探针关闭配置为`SetRestartOnClose=0`、`SetSkipDebugDeInit=1`，保留应用DWT时基并禁止退出自动resume；复位等待须有保留RAM cookie被新main清除，不能只依赖旧phase或启动计数。SysTick独立门磁采样及设置A2释放接收阶段已纳入统一修正包08，并统一更新实物为应用12；人工门磁输入可复现但极性相反，集中修正与完整实物资格见JG_M01权威条目。

实际记录确认必须在批次发送结束的空闲窗口进行；BUSY拒绝不表示来源已释放，禁止凭失败盲目重发。当前异常默认UTC来源保留，统一修正包08在转换层隔离2024～2099以外的日期；来源页释放及统一更新计划证据见JG_M01集中实物条目。


防拆发生通知的软件候选及模型/告警模板已加入主仓源码，资格位14默认关闭；实物应用19未升级。详见[上下行差异计划的R02记录](../docs/JG_M01_CAPABILITY_GAPS_AND_PLAN.md#R02%20防拆发生通知软件切片（2026-10-19）)。宿主通过不代表固件可烧录：64KB容量切片已通过（ROM65532/65536、静态RAM32160/32768；含8KB栈，峰值未验），但旧来源模型迁移、v4页维护/回退、整包与实际平台闭环仍待完成。


自动业务确认与队列回收已有PC专用布局3离线候选，尚未替换实板：平台摄入提交后按原消息/模型/类型回执，设备全部业务确认后回收来源；确认丢失走独立补查，不凭PUBACK删除。主队列9槽之外新增各9槽隔离/报警溢出存储；应用分区80KB，取消片内压缩恢复缓存，恢复只走PC/J-Link备份。原布局2仍是存量默认，不可仅写布局3应用；统一迁移、容量边界、候选摘要及尚未完成的满载报警实物验收见[差异计划R05-S1](../docs/JG_M01_CAPABILITY_GAPS_AND_PLAN.md#R05-S1%20自动业务确认、隔离与满载补报候选)。

2026-10-26隔离原件进展：确认失败只对落盘IO重试，原件已被其他已授权路径确认/搬移时退出pending并重扫；新增主库9/9满载直报、溢出、旧1.0.0模型及PC竞态宿主向量，完整宿主套件通过。当前源码布局3应用链接为71600/81920字节、静态RAM32296/32768，BIN SHA256=`041522925522924a04acc1cd1c786a4278f6047e59517e9474618fbd0da7cc49`；**未烧录/未安装/未接实板**。0200隔离表在临时PG以桩表执行了幂等、四ID唯一、RLS、权限及原始时间边界合同，主库仍未执行（0180/0190未就绪）。9条隔离原件实为6条1.1.0与3条1.0.0，真假发布事实待目标库核对。详见[差异计划本片回执](../docs/JG_M01_CAPABILITY_GAPS_AND_PLAN.md#R05-S1%20隔离原件开发：确认失败活性、后端合同与临时PG合同验证（2026-10-26）)。
