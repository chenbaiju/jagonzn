---
aliases:
  - JG-M01上下行差异与开发测试计划
status: active
baseline_date: 2026-10-16
baseline_firmware: Boot11-application19
last_updated: 2026-11-12
---

# JG-M01 上下行差异与开发测试计划

> **2026-12-01 归档迁移说明**：AT32 与 JT808 源码及配套文档已统一归档至 `jagonzn` 仓库 `jagonzn-device-sdk/{at32,jt808,docs}`，源码文件统一采用 `jagonzn_*.{h,c}` 命名，后续由安智云（`jagonzn-service`）承接全部平台后端能力。

本文件按负责人要求从 [JG-M01验收记录](JG_M01.md#上下行范围复核与防拆电量缺口)迁出，统一维护本次原工程、当前固件和物模型的差异，以及针对差异的开发任务、测试任务和验收状态。后续实质更新在此接续，原页保留导航，不重复维护差异正文。

## 2026-10-27 当前基线及自主启动与隔离组合容量

负责人确认本机 Windows 测试产物存于 `D:\jagonzn\.private`，不提交 Git；本次产物在忽略目录 `.private/at32-validation/continuation-20261027/`，不改变其他环境的存储安排。本轮已按负责人授权完成布局3→4测试板重建、完整目标写回、重新保护及断电后自主启动验证；没有下发锁控动作。实际过程含AT32专用加载器隐式解除FAP及复位的异常，详见下方安装审查记录。

| 范围 | 实际结果及边界 |
| --- | --- |
| 当前台架 | 初查本机 API 8080、Broker 1883、PostgreSQL 5432 监听，TLS 桥18883／签名授时18884未监听；设备旧数据库 ONLINE 时间不新鲜，第一次ICMP未响应。负责人确认已接电和网线后，后续ICMP响应，邻居 MAC `70-19-88-8E-A8-24` 与历史新板一致、地址 `192.168.1.142`。恢复绑定 `192.168.1.99` 且只允许实板与本机来源的TLS桥（PID 32012）和双NTS签名授时（PID 31500）；证书链/主机名及TLS1.2套件核对、无凭据Broker CONNECT拒绝、授时160字节响应的工厂公钥签名和新挑战匹配通过。CA证书有效至2026-11-21；不认领Python STRICT扩展通过。 |
| 本轮实板基础闭环 | 桥建立实板连接，Broker可见设备会话；平台 `lastOnlineAt=2026-10-27T02:57:58Z`，正常API影子于 `02:58:29Z` 更新，真实属性历史含门磁、在线、开锁计数和BLE连接位。`readDoorState`、`readFirmwareVersion`、`readRelockDelay` 均SUCCEEDED，结果分别为门磁关闭、网口2.2.0-dev／锁控14、5秒。证据为 `readonly-commands.json`、`property-history-current.json`、`messages-current.json` 及本轮两个服务日志；未证明完整冷启动、动作、断网恢复或长稳。影子中的历史发生通知值不能解释为当前持续故障。 |
| 目标库只读 | 设备类型的 1.0.0、1.1.0 均为已发布；隔离两表已存在，目标设备隔离证据数为0。Flyway 已记录 0200 成功、0180/0190 未出现；0200 数据库 checksum `-1604066577` 与当前工程 SQL 的 Flyway 行 CRC32 一致，工程与 target SQL SHA256 一致。0200 的安装时间为数据库记录 `2026-10-26 15:57:09`，执行主体及启动过程未追溯；本轮未执行迁移。此事实更新文末当时“0200未执行、模型发布待核”的旧快照，但不证明完整顺序升级资格，亦不能以 repair、乱序或直接补执行历史迁移掩盖差额。 |
| 实际布局3组合构建 | 当前 `85301bc6` 源码、原固定 BearSSL、ARMCC 5.06u6/build750、已安装候选同 Boot ABI、真实片内供应实现、自主启动及隔离功能，采用关门电平1、multifile、compact 配方。O3 首轮链接失败，L6407E 有 `0x97c` 字节段无法放入；O2、O1 分别失败，未放入段 `0xa04`、`0x1a20`。三次均未生成可用 BIN/HEX，原始逐单元及链接日志在 `autonomous-quarantine-build-01/` 至 `-03/`。 |
| 仅容量诊断 | 复用 O3 对象，离线将应用链接区临时扩大至 `0x18000` 后链接，得到 ROM 84456、静态 RAM 32696 字节，较实际应用区 81920 字节超 2536 字节；RAM 数值含既有分配栈，运行峰值未验。与旧自主候选 map 对照，新增的隔离回执解析、轮询、精确删除、封包和银行扫描分别占472、450、320、272、264字节，另有其他接线和只读数据；仅是定位，不代表可直接删除或这些数字能全部节省。该虚拟应用区越过真实业务分区，诊断 AXF **不可烧录**，不是通过的目标构建。见 `size-diagnostic-01/diagnostic.map`、`link.log`。 |
| 安装恢复边界 | 负责人确认无备用板，当前板即测试板，可以刷固件。当前绑定布局3 Boot 对应用完整性失败只等待 PC/J-Link 恢复，不具备片内缓存安装通道；板已开启 sLib/FAP，历史审查明确解除保护可能导致整片擦除。尚无可装入的新候选及已证明的保护后安装、现存记录和身份材料迁出方案；先形成完整目标及恢复方案，不把允许刷写等同已有方案或记录均已回收。 |

### 布局4容量与恢复切片（2026-10-27）

负责人同意按既定顺序持续执行，确认无备用板、该测试板可以刷写、J-Link及接线可用；Windows本轮产物继续放`.private/at32-validation/continuation-20261027/`。仍保留目标、身份、实际记录和恢复证据，不将测试板可刷写解释成现存来源已经迁出。

| 四维判断 | 事实、推理及限制 |
| --- | --- |
| 事实／容量优化 | 以现有源码和同一目标工具链复测，禁用内联后诊断ROM从84456增至85104字节；复用UUID校验实验只降60字节，仍超原区。两项只在隔离副本或临时试验，不保留其源码改动。 |
| 事实／记录布局 | 安装时经DPAPI封存的整片目标摘要匹配历史回执；其 `0x08019800..0x0801A800` 全FF，旧归档／溢出四页分别是有效v5页，归档两页代际11/10、计数9/8，溢出代际5/6、计数1/0。可按页原样复制且CRC保持；这是安装时快照，**不是保护后当前实板读回**，不能证明启动后新增记录及种子计数。 |
| 推理／实验布局4 | 保留配置 `0x08017000..0x08017800`、早期来源、种子、计数和sLib既有地址；应用扩至 `0x08002000..0x08017000`，归档／溢出四页改至 `0x08019800..0x0801A800`，尾部来源/命令四页不变。隔离试验显示该几何下Boot及包含自主启动和隔离回收的应用可链接，但需要独立布局编号、实际页迁移、完整安装与中断恢复合同；不能将旧编号3用于该布局。 |
| 已实施／软件边界 | 实际源码新增实验布局4宏、编号4元数据识别、八页映射和显式构建选项；旧布局2/3保留。`layout4-formal-02/` Boot为5788/8192字节，应用84456/86016字节、静态RAM32696/32768（含分配栈），实际AXF/HEX/BIN一致并绑定Boot ABI；二者构建回执均强制 `notFlashable=true`，现有组包工具拒绝布局4。静态调用图4776字节另有循环/函数指针未知，不能代替运行栈峰值。 |
| 验证／缺失 | 当前源码的Windows/WSL完整宿主套件、布局4 Boot及页地址向量、实际目标构建通过；Boot向量覆盖编号2/3拒绝、最大边界、摘要损坏、缓存字段、非法向量且无擦写。旧布局3 Boot和非自主应用重新构建通过，不能代称旧实板回归。旧组包器和工厂材料入口均拒绝实验布局4，28项资源／组包／工厂工具用例通过。布局3→4的受保护板安装/记录迁移、断电恢复及真实平台隔离回收须分别验收。实板保护开启，不能将封存快照视为现状或无损升级计划。 |

正式源码先保持不可烧录，下一步实现并验证独立布局4元数据/组包与严格记录迁移、保护解除及同候选恢复方案；完成受控备份和明确记录缺口后再执行测试板重建。特别是现有种子存储以工厂密钥/nonce和单调计数共同保护，不能将旧快照的计数回滚到0并复用同一密钥/种子；若需整片重建，须设计并验证新鲜独立随机材料、配置重新封装与身份/记录域连续性，不能只复制旧工厂镜像。计费路线合同、数据库迁移顺序、长稳及栈峰值仍开放，不认领实板回收通过。`verify-docs.py --base-ref HEAD --skip-maven` 和 `--policy-only` 均被既有固定原件 `jagonzn-service/src/test/resources/console-task-solar/newyork-20260308.json` 摘要不符阻断，未更改原件或冻结清单，不认领文档门禁通过。

### 布局3→4历史快照审查目标（2026-10-27）

负责人要求执行迁移、解除保护、重新置备和恢复并实板验证。本轮完成离线审查及探针只读核查，不将原先“可刷测试板”解释为来源已迁出；未解除保护、擦写或复位实板。

| 四维判断 | 结果与边界 |
| --- | --- |
| 事实／记录来源 | 记录审查工具（`jagonzn-device-sdk/at32/tools/layout4_migration_review.py`）校验布局3元数据/Boot/应用摘要、双份输入一致、目标页空白、银行代际及有效页身份域，原样复制全部四页（包括损坏的非活动页），输出明确非执行结果。合成反例覆盖不同输入、损坏应用、目标非空、代际歧义、错误身份和损坏备用页。安装时封存目标回读2/9/0，**同一份历史镜像两次传入不是独立双读回，也不是当前板端快照**。 |
| 事实／审查目标 | 目标构造（`jagonzn-device-sdk/at32/tools/layout4_target_review.py`）及封存入口（`jagonzn-device-sdk/at32/tools/prepare_layout4_snapshot.py`）仅接受同ABI、源码摘要匹配、`notFlashable` 的布局4实验制品；对旧快照生成新的配置密钥、种子和nonce，认证解密前后长效配置比对一致，校验原记录身份域和早期来源域，保留历史早期双页与业务尾页，按原字节迁移四页。审查目标含秘密，仅在进程内处理并以当前用户DPAPI封存；`.private/at32-validation/continuation-20261027/layout4-snapshot-review-02/review.json` 及 `target.dpapi` 均标为非执行，目标SHA256为 `55ba1a4341144fdfe02aaf49c5c7fe8416d871eed6569038fd7131a9d6a76d81`。 |
| 验证／限制 | 当前输入真实目标的C宿主Boot检查验证编号4、Boot/应用摘要、向量及不写Flash；记录/目标审查9项合成用例通过，覆盖旧密钥或种子复用、错误身份、损坏封套/种子、向量和容量拒绝。仅为软件与历史快照资格，不代表正式包、当前目标、物理迁移、持久回执或中断恢复。 |
| 事实／保护 | 厂商F415手册规定低级FAP解除将自动触发主Flash整片擦除；sLib解除也会触发主存擦除。现有保护执行器只设置保护，明确禁止解除；现有写入执行器避开末尾业务页，不能直接用于整片擦除后的重建。当前没有可用的解除/重建/中断恢复实板执行器，不以旧工具的设置保护回执代签。 |
| 事实／后续决定与探针 | 负责人明确若无法安全导出，允许丢失历史快照后的测试数据；历史快照内记录仍保留。新生成 `layout4-snapshot-review-03` 的目标SHA256为 `6d4e0e566a2f224a504951f7fda746adbde2f8a7f072adf4e8de0be04922f1e9`，新sLib密码与目标一起DPAPI封存，完整目标C宿主Boot校验通过；仍标非执行。负责人确认接入SWD后，J-Link识别到历史探针，VTref=3.701V，但1000及100kHz均无法连接目标；两次均未请求复位、暂停或写入。板端电压无本轮新实测，不能把历史参考电压例外视为当前测量。 |
| 事实／重接后只读核查 | 负责人检查并重新接牢后，SWD在1000kHz连接成功；探针序列号与历史一致，VTref=3.668V，UOB=0x03FFFFFE、EPPS=0xFFFFFFFF、SLIB0=8、SLIB1=0x1D03A073，符合历史低级FAP及sLib状态。UID三个地址均返回全1，其摘要不匹配历史UID；可能受保护屏蔽，但未证明原因，不能认定为同一MCU或另一块芯片。按已安装候选历史MAP只读RAM，MAC和IP与联网板匹配，属于辅助关联而非唯一身份；两次紧邻采样未证明运行计时推进。本轮未请求halt/reset/write，证据 `layout4-readonly-02/read-proof.json`、`layout4-readonly-03/read-proof.json`。VTref高于通常3.6V上限；与历史参考例外相差0.078V，但板端Vdd没有本轮新实测，不冒充当前电气验收。旧sLib密码封存可用当前用户DPAPI解开，密码及页范围字段存在、绑定的旧目标摘要与迁移快照一致；未向设备尝试密码，不能证明解除流程或密码有效。 |
| 验证／复核 | 迁移、目标、中断恢复及既有组包/保护时钟共32项Python用例通过；首次直接discover因未设置工具模块路径而导入失败，补充PYTHONPATH后通过，失败不作为产品逻辑错误。目标03的C宿主校验通过；这些均不代表实物擦除和恢复经过验证。 |
| 恢复预案／验证 | 首次启动前恢复规划（`jagonzn-device-sdk/at32/tools/layout4_recovery_review.py`）只接受同目标、同芯片、保护和sLib已关闭且可靠证明尚未启动的输入，拒绝不兼容Flash字节；排序为数据/应用、元数据、最后Boot，保持CPU暂停、逐页和整片核验。`preboot-simulation.json`以全FF模拟输入产生102页，仅属合成规划，不证明实板状态或恢复资格。若发生或无法排除首次启动，不能将相同种子和计数重置重装。 |
| 缺失／推理 | 自历史快照后的记录及当前种子计数未读出，按负责人决定允许作为测试数据丢弃，但不能将其表述为已迁移。仍须完成带真实状态辨识的解除及中断恢复执行器、目标UID/保护寄存器与连接状态核对、实际目标绑定和故障回归；目标唯一身份尚未独立核实，解除及目标写入尚未执行。 |

**2026-10-27 后续决定与电气复核。** 负责人表示J-Link参考电压3.668V属于其可接受的测试板条件，并明确要求执行烧录；此为本板的风险决定，不是新的VDD实测或对芯片规格的更改。雅特力[AT32F415产品资料](https://www.arterychip.com/en/product/AT32F415.jsp)给出的供电工作范围为2.6～3.6V；[数据手册](https://www.arterychip.com/download/DS/DS_AT32F415_V2.02_EN.pdf)给出的4.0V为绝对最大额定值，不是允许正常工作的上限。探针参考电压与芯片VDD不是同一测点，当前不能判定实际VDD超限或合格。用户授权烧录已经明确，后续无需再次请求烧录许可；执行器及真实状态资格仍须完成，不能以授权代替技术验证。

**中断日志审查增量。** 新增安装日志离线审查（`jagonzn-device-sdk/at32/tools/layout4_install_journal.py`），校验目标摘要与阶段顺序，区分意图已登记和硬件实际状态；单靠持久日志一律不能证明未擦除、未改保护或未启动，不能凭它恢复旧随机材料。它不是落盘执行器，也没有连接硬件。相关及既有迁移/目标/恢复/保护用例共34项通过；`git diff --check`通过。F415手册解除sLib要求写密码、等待并系统复位后读状态，解除低级FAP亦需擦选项、写A5并复位；这些步骤与暂停、看门狗、整片恢复和上电启动的耦合尚未形成经过故障验证的实物执行器。未请求暂停、复位、解除保护或擦写；用户授权已记录，未把离线日志审查作为实物验证。

**专用执行器实现及连接失败（2026-10-27）。** 已新增 解除状态机（`jagonzn-device-sdk/at32/tools/layout4_unprotect.py`）、整片重建（`jagonzn-device-sdk/at32/tools/layout4_rebuild.py`）、执行编排（`jagonzn-device-sdk/at32/tools/layout4_install_execute.py`）、窄硬件适配（`jagonzn-device-sdk/at32/tools/layout4_native_io.py`）和 Windows入口（`jagonzn-device-sdk/at32/tools/layout4_native_install.py`）。新入口绑定封存目标、同ABI构建回执、历史密码与UID摘要；只在确认暂停/冻结、保护关闭和全片擦除态后按页写入并逐页及整片读回，重新保护后要求完整断电，异常不自动重试。持久化阶段意图不含密码；重连后不能仅凭日志断言未启动。模拟覆盖错密码、状态与UID不匹配、控制器报错/忙超时、部分写入、暂停失效、读回损坏和流程中断；相关48项测试通过，模拟不证明实板控制器、加载器或断电恢复通过。

预检发现两个源码文件因CRLF与构建时LF字节不同而触发摘要拒绝；仅恢复为与构建回执一致的LF，重新校验真实封存目标、旧密码及候选源文件绑定通过，未绕过摘要。AT32F415专用加载器只读连接失败，日志 `layout4-loader-diagnostic-01/readonly.log` 显示InitTarget DAP初始化失败；随后通用Cortex-M4只读连接也失败，`layout4-cortex-diagnostic-01/readonly.log`。两次命令均未显式发出halt、reset、解除保护或擦写；厂商初始化脚本内部效果没有独立证明。随后板端ICMP不通，不能判断是连接尝试导致还是供电/接线等其他原因；台架两个端口仍在监听。已请负责人检查供电、网线及SWD接线，恢复连接前停止实际安装。当前无实板解除、重建或保护成功回执。

**实际安装及自动解保护事件（2026-10-27）。** 负责人再次确认接线和供电稳定后，AT32专用J-Link加载器连接恢复，网络可达；其 `InitTarget()` 日志明确打印“Security protection is set. Device will be unsecured now.”并执行复位。这一芯片专用脚本的隐式解保护没有被之前的“只读”命令意图识别，是本次流程失误；其后UOB从0x03FFFFFE变为0x03FFFFFC、Boot起始字及元数据起始字全FF，符合低级FAP解除触发主存擦除；未以两处采样声称完整擦除。事后可读UID摘要与历史板完全一致，sLib仍启用、原默认选项可读，CPU暂停。日志保留 `layout4-loader-diagnostic-02/readonly.log`、`layout4-post-auto-unsecure-01/proof.json`。先前“未显式请求擦写/复位”不能解释成芯片专用初始化没有副作用。

已修改执行入口：先用通用Cortex-M4检查FAP、芯片UID、暂停及sLib；FAP仍启用时禁止连接AT32专用加载器，避免重复隐式解锁。按FAP已关闭、sLib仍开启的实际状态，使用封存旧密码解除sLib，重新核UID和选项，确认整片擦除态后写目标 `6d4e0e566a2f224a504951f7fda746adbde2f8a7f072adf4e8de0be04922f1e9`。`layout4-hardware-install-02/events.jsonl`记载已完成逐页及完整128KB读回，随后sLib新密码和范围设置、复位后CPU D-Code公开头核对通过；已擦选项区准备低级FAP。原执行器错误地要求UOB立即显示保护而停止，原事件和错误保留，不改写为成功；只读复核选项16字节全FF、UOB仍0x03FFFFFC、sLib范围正确、CPU暂停，sLib外129024字节与目标一致（`layout4-post-write-readback-01/proof.json`）。已修正程序为等待完整断电后再核低级FAP，不能仅凭选项字节认领保护已生效；新固件冷启动、真实记录处理及断电恢复仍未验收。已请求负责人先断开SWD，再完整断电并上电，随后核实自主联网与保护状态。

**断电后实板结果与最终边界（2026-10-27）。** 负责人确认先断开SWD并完成12V重新上电；网络恢复、真实签名授时/TLS连接出现。第一份数据库只读回执仍为OFFLINE，随后Broker真实会话及数据库更新为ONLINE（lastOnlineAt `2026-10-27T06:30:07.946574Z`）、新数据 `06:30:40.222Z`；不将第一份离线结果删除或用TCP连接替代MQTT成功。正常公开API三项查询均SUCCEEDED：门磁关闭、网口2.2.0-dev/锁控14、回锁延时5秒。负责人随后重新接SWD，**仅选通用Cortex-M4**只读确认UOB=0x03FFFFFE、EPPS=0xFFFFFFFF、sLib范围115/116/116正确、DHCSR未置暂停位，低级FAP与sLib实际生效；但该DHCSR读数随后核定还含Lockup，不能据此认领CPU正常运行，见下方修正。未用专用加载器重新连接。

平台隔离原件现有12条、48个原ID映射。将历史布局3快照内主队列2条和归档9条逐条与数据库比对，11条来源全部存在，96字节原件SHA256、原身份域、原模型版本、rawUtc及全部四个原ID完全一致；其余1条属本次运行新增，不将12条全部计为迁移数。这证明历史11条原件已跨布局保留并实际入库；没有将原未校时来源改写为今天发生的业务告警，亦未人工确认删除。板端持久银行是否全部自动回收尚未独立读回，父验收不因此全关闭。证据 `layout4-after-power-cycle-01/queries.json`、`quarantine-source-match.json`及 `layout4-protection-final-01/proof.json`；总回执 `layout4-closeout.json`。

最终67项相关Python模拟/工具测试通过，`git diff --check`通过。代码覆盖解除保护、写回、中断保守拒绝和等待POR状态；本轮实际FAP解除由J-Link InitTarget隐式完成，因此不能认领自编低级FAP解除分支已在芯片执行通过，也没有实际随机断电打断每个写页位置的恢复证明。目标随机材料已经实际运行消耗，不能再将本次封存目标当作可重新置零计数的通用恢复镜像。运行栈峰值、寿命、长稳和完整任意断电恢复仍开放；仓库文档门禁仍受既有固定原件摘要不符阻断。未提交、未推送；其他已有修改保留。

**回收核验与调试态修正（2026-10-27接续）。** 本轮先尝试在固件自然读业务页时用硬件断点采集RAM副本，真实AXF/BIN和MAP的读页符号已离线绑定；实际入口在复位前因旧 `Commander.running()` 无法解析新版IsHalted回执而停止，没有执行预想的软件复位。原回执 `layout4-storage-reclaim-01/proof.json` 中resetRequested=true只表达预想意图，不能作为复位已执行的事实。随后只读核到CPU通用寄存器全部为0，无法可靠取得函数参数；没有据此继续设置断点、注入代码或改PC。试验源码/测试已封存在该目录attempted-tool-snapshot，查无其他工程消费者后从本轮新增源码中撤出，不将该不适用路线作为正式工具留下。

用同版ARMCC编译offsetof及sizeof，静态断言与已装MAP中4680字节运行时一致，取得准确ABI偏移；35.322秒内8次内存采样主队列count=0、代际341、错误0、隔离状态0，但ticks和确认计数不增长。DHCSR=0x01090001的bit19为S_LOCKUP，bit17才是S_HALT；冻结CMSIS core_cm4.h第1422～1429行可复核。此前“未暂停即CPU正常运行”的判断错误，`layout4-closeout.json:cpuRunningAtFinalRead`及此前文案不能继续作为运行资格，原件保留，补充 `layout4-lockup-correction.json` 和 `layout4-runtime-reclaim-01/review.json`纠正。本轮没有认领这段采样为稳定或持久银行回收通过。`native_probe.py`已改为直接读取DHCSR并拒绝Lockup/未启调试状态，测试覆盖实际0x01090001及暂停/运行回执，避免语言解析和PC读取依赖；相关94项回归通过。

负责人按请求断开SWD并完整断电重新上电后，改用纯网络观察。`layout4-network-observation-01/review.json`记录98.001秒窗口，10/10正常API样本ONLINE、真实MQTT可核3个不同属性messageId、三查询SUCCEEDED，隔离报告/补查为0，未观察到原11条重发；跟踪原始字符4691小于200000请求上限、无解析损坏，临时跟踪已删除，原件以DPAPI封存。跟踪在此次上电之后启动，不能认领覆盖启动最初全部消息，也不是长稳验收。原11条逐字段入库证明仍成立；主/隔离/溢出三个持久银行的独立回收读回尚未取得。后续应先通过固件受控诊断暴露回收状态与代际，避免为读取受保护Flash解除FAP或将再次调试接入当成无扰观察。本轮结束保持SWD断开，不重刷、不改随机材料、不发送锁控动作。

**受保护银行诊断候选及实板重建（2026-10-28）。** 固件以可选 `TL_STORAGE_DIAGNOSTICS` 读取经校验的主、归档、溢出持久银行计数和代际，复用既有设备认证 MQTT 运行日志及项目管理者查询，低频发送，业务优先；不发送记录原文、身份材料或凭据，也未变更已发布物模型。宿主向量验证三银行、错误拒绝、空闲调度和日志编码；Windows/WSL完整宿主回执 `storage-log-host-03/host-receipt.json` 通过。ARMCC应用85132/86016字节、静态RAM 32720/32768字节（含分配栈），运行栈峰值未测，不能据此认领资源余量合格。

本次目标 `f3d242b239bd3c38922e99c20f8bef1c441c0bda3a8ec7378476205dbbbde68e` 的应用SHA256为 `eef5f3f5748bd00d570a6abb55869f77ae9c6a23fd0e23e72a6700e0554fef19`，从历史布局3快照重新构造并使用与实际已装目标均不同的新随机材料；预置11条为历史原件重放，不能代表擦除前受保护板当前状态，负责人已允许丢失快照后的测试数据。专用执行器实际完成旧sLib解除、明确的低级FAP解除、擦除后UID核对、103页及整片读回一致、设置新sLib及FAP选项；回执 `storage-log-install-01/receipt.json`。这次首次实板执行自编FAP解除分支，但随机断电故障恢复未被证明。负责人确认断开SWD并重新上电；本机授时、TLS与后端进程此前停止，恢复后Flyway确认545项验证且无需迁移。平台恢复ONLINE，三项只读命令SUCCEEDED。同一boot的三次平台日志依次显示主3/336、归档9/11、溢出0/6 → 主0/339、归档0/26、溢出0/6 → 同样0/339、0/26、0/6，后两次相隔约60秒；受控MQTT跟踪观察到隔离报告和回执查询，跟踪在首次诊断后启动且已移除。重新只读比对数据库，历史11条的96字节摘要、身份、模型、原始时间及全部原ID均匹配，数据库共14条不能全部计为历史11条。证据为 `storage-log-live-01/proof.json`、`latest-logs.json`、`commands.json`、`quarantine-source-match.json`；仅认领本次历史快照重放的银行回收，不推断擦除前未知实时记录。启动路径须通过FAP及sLib状态检查才能供应身份材料；按已读回的候选代码和此次成功上线可间接支持上电时保护检查通过，但本次没有重新连接调试器独立读取保护寄存器，不能称为寄存器复核。未验证随机断电、寿命、长稳及运行栈峰值。

文档固定原件摘要差异确认为Windows检出CRLF：三份原件恢复为与Git HEAD及冻结摘要一致的LF字节，并用 `.gitattributes` 固定；冻结清单未改。`verify-docs.py --base-ref HEAD --policy-only`通过，Windows Flyway检查41项通过；完整正文链接检查仍因历史Console链接和缺失证据路径失败，不能报告完整文档门禁通过。原始历史失败记录保留。

**运行栈测量准备（2026-10-28）。** 原受保护运行候选未预填栈，连接通用调试器曾导致Lockup，不能从其历史RAM推算水位。新增仅显式启用的测试选项 `--stack-watermark`，在应用 `main` 入口校验MSP及8KB栈地址并短暂屏蔽可屏蔽中断，向当前MSP以下保护间隔之外填充标记；复用受认证的低频运行日志报告 `stackWritten`。标记被覆盖的最深位置只提供写入范围下界，未覆盖Boot/C运行库早期过程、未写入的已分配空间或未执行场景；不能将其作为最坏栈峰值。初始化不满足条件报告不可用，保护区未被覆盖不能计作观测水位。宿主合成向量覆盖非法地址拒绝、写入边界、保护区及扫描；目标编译结果和后续实板另记。

独立ARMCC测试候选应用 `c521d04459450d81d1cdce5cefe6dc1c6b5d5d56c5f70ed1aa592dd4003eb46d` 为85340/86016字节，静态RAM 32720/32768；栈区域 `0x20005f90..0x20007f90` 为8192字节，水位头文件已绑定构建摘要。候选目标 `62f3d182cea3422dafa5905f54df155febb8019be4cf9c179e2bb1ba51bfbcd3` 从历史布局3快照构造，新材料与当前实际安装目标不同，C宿主完整目标校验通过；仍不是当前受保护实板数据导出，可能丢失快照后的测试数据按负责人此前授权处理。`stack-watermark-host-02` 与 `-03` 的控制客户端测试分别发生普通/丢PUBACK场景EOF/超时，`-04` 的命令客户端丢PUBACK场景出现非预期发布包，失败原件保留，不能推断根因或以此前候选的全套通过替代当前版本；等待当前候选完整回归和实板验证。最终相同源码的 `stack-watermark-host-05/host-receipt.json` 完整通过，包含新水位及运行日志向量；三次客户端间歇失败根因仍未确定，不因重跑通过而关闭。负责人接回SWD，`stack-watermark-install-01/receipt.json` 记录目标已完成明确解除保护、103页及整片读回一致、设置sLib和FAP选项；实际FAP生效需完整断电，栈峰值仍开放。

**栈水位实板初测（2026-10-28）。** 负责人确认先断SWD，再完成12V断电重上电。候选自主上线；平台同一boot先于uptime 33369ms记录主0/339、归档7/19、溢出0/6、`stackWritten=4832`，60秒后记录主0/339、归档0/26、溢出0/6、`stackWritten=4832`；这是自应用main测量起、已执行场景中最深被改写字节距栈顶的范围下界，不是全部8192字节栈的可靠余量或完整峰值。设备早期代码、未写入栈帧、异常/最大负载仍未覆盖；按构建器ARMCC调用图、实物场景和栈水位分别核对，资源验收继续开放。证据 `stack-watermark-live-01/proof.json`，低级读保护通过供应者启动检查间接支持，没有重新接调试器独立读寄存器。

同候选 `readDoorState`、`readFirmwareVersion` 成功，`readRelockDelay` 返回 FAILED/COMMAND_EXPIRED，已保存 `stack-watermark-live-01/commands.json`，不把本次三查询写成全通过。本机 `w32tm` 状态为未同步／Local CMOS Clock；独立双NTS核查本机墙钟超前约1491ms，区间误差预算约67.4ms（`host-nts-offset.json`），两条设备诊断消息的UUIDv7按固件UTC生成，与本机接收时间分别相差约1612ms和1499ms，该差值还包含传输/处理延迟（`message-clock-evidence.json`），支持时钟差方向，但不是命令处理瞬间的直接时钟读回。命令受理按UUIDv7签发时间、设备当前时间及配置的不确定度校验；本机超前可能解释这次拒绝，尚未证明是唯一原因。先恢复本机可信时间并重测偏差，再同候选复验；不得放宽设备防过期检查或以失败替代关锁动作资格。三次宿主客户端间歇失败与此实板命令拒绝的关系未确立，分别保留。

**只读命令与时间复查。** 负责人指出Windows时区是UTC+8并愿意配合语音观察；时区正确不说明墙钟秒级误差。双NTS复测本机比认证时间快约1494ms，误差预算约65ms（`stack-watermark-live-01/host-nts-offset-recheck.json`）；Windows Time状态为未同步/Local CMOS Clock，`w32tm /resync` 因访问被拒绝（0x80070005）未能执行。再次仅发送一次 `readRelockDelay`，平台SUCCEEDED；按此命令独立建立并移除MQTT跟踪，抓到ACK及SUCCESS，平台命令UUIDv7时间比设备ACK消息UUIDv7时间快756ms，受网络与处理延迟影响，不能单凭该差值推定设备精确时间（`clock-command-proof.json`及DPAPI封存跟踪）。前次COMMAND_EXPIRED及此次成功并存，不能推断根因已完全关闭；继续核校本机时钟和当前候选命令边界。负责人可以观察语音及机械动作，该观察不等同串口TX/RX电平、专用回包或自动成功关联；本轮未下发开关锁。

**主动关锁准备时延时设置未确认（2026-10-28）。** 负责人完成Windows同步后双NTS复测本机偏差约+14.36ms、认证区间预算约75ms，`readDoorState`、`readFirmwareVersion`、`readRelockDelay`均SUCCEEDED，回锁延时读回5秒；平台当前无未终态命令，负责人确认锁住且可观察。为给关锁动作留出时间，仅派发一次 `setRelockDelay(30)`，平台在约6.2秒返回FAILED/EXECUTION_RESULT_UNKNOWN；随后只发一次独立 `readRelockDelay`，仍返回FAILED/EXECUTION_RESULT_UNKNOWN，无法确定当前实际参数是否已改变。固件源码显示超时会对无事务号的ACK及延时反馈设置保守隔离，可能使后续读回也无法确认；本轮无串口波形，不能确定首个写命令或锁控回包实际发生。已暂停自动开锁/关锁和重复设置，已请负责人在安全状态以手动开锁观察自动回锁时长；负责人手动密码开锁观察：设置30秒后约30～40秒自动回锁；随后仅发送一次恢复5秒，平台仍FAILED/EXECUTION_RESULT_UNKNOWN，再次手动密码开锁观察约5秒自动回锁（`human-relock-observation.json`、`restore-request.json`）。人工回锁时间支持恢复，尚非参数读取或精确计时，不清除未知命令。对已烧录目标的离线历史命令页复核含四条UNKNOWN：OPEN、CLOSE、VOICE、TIME；运行时初始化会对这类记录设置通用ACK隔离，并对OPEN保留未决屏障，实际保护板当前页不可直接读回（`historical-journal-summary.json`）。四个历史命令ID经正常API分别关联为OPEN超时及CLOSE、VOICE、TIME结果未知（`historical-command-correlations.json`）；旧OPEN历史记载计数11→12但缺该次动作的独立关联证明，不能把今天的手动开锁追认为旧命令成功。新增宿主控制向量验证历史未决动作隔离ACK后、延时写超时又隔离后续09回报的代码路径（`control-taint-vectors.log`）；这是合成因果复现，不能认定现场具体回包或证明源状态实时一致。现有OPEN对账工具依赖可读双备份，仅支持指定OPEN，不能在受保护板无损使用，也不能据人工回锁自动把四条历史记录改为成功。命令尝试后的同boot两次日志显示 `stackWritten=5880`，较空闲初测4832增加，仍仅为写入范围下界（`stack-post-command.json`）。证据 `close-physical-20261028-01/prepare.json`、`delay-after-unknown.json`；系统时间与命令查询见 `stack-watermark-live-01/host-nts-offset-after-sync.json`、`commands-after-sync.json`。

**受保护命令对账与反馈取证方案（2026-10-28）。** 当前输入分三类：①上次整片写入前经DPAPI封存目标中四条历史UNKNOWN及其平台终态；②此次两条延时设置的公开API/人工观察；③现保护板上新增日志、回复隔离状态和串口回包，尚不可从SWD无损读取。前两类不冒充第三类实时快照。老OPEN虽有计数变化，但缺唯一对应证明；人工5秒回锁仅支持当前行为，不得改变历史平台终态或自动把它标记SUCCESS。

执行顺序与门禁：先以受认证、仅管理者可读的低频日志报告命令持久银行代际/条数、PENDING/UNKNOWN及UNKNOWN OPEN数量、回复隔离位、A2帧计数及末次单字节值；不输出凭据、密码、卡号或任意原始载荷，不写业务页，也不清屏障。A2计数只证明解析到的帧，不证明TX到达或与某次命令一一对应；错误长度的值标不可用，掉线/重启或计数回绕不得猜关联。目标必须绑定真实芯片工具链、明确opt-in、宿主错误/隐私/越界回归和完整目标审查；现有FAP/sLib和栈空间约束不因诊断放宽。当前运行固件没有该诊断，而受保护板没有已证明的无损更新/日志导出；测试板重建若使用旧快照，则最新持久页未知，须明确按负责人此前允许丢失快照后测试数据执行，并保留平台、封存目标及本轮原始回执。不能把合成重建的条目或旧目标冒充实时读回。

收集诊断后只允许生成逐命令人工审查表：命令身份、原参数摘要、平台终态、设备持久状态、物理观察、回包事实、证据来源与缺口分别列明；已确认行为可记为人工观察，来源不足继续UNKNOWN。若要解除OPEN/ACK隔离，必须先形成已验证的可恢复维护流程及可信的锁控复位/串口排空边界、精准逐条对账和不可重放记录；仅凭等待、普通ACK、门磁或语音不能断言旧命令完成或消除迟到帧。当前旧PC对账器依赖无保护双份实时备份，不能直接应用；当前物模型没有受控对账接口，不能臆造云命令或清空Flash绕过保护。

主动关锁取证仅在时间、门态、锁具空闲和旧未知命令风险已明示后执行单次；人工观察单独登记，MQTT命令/终态、固件UART发送结果、接收计数与时间各自留证。只有存在可信的执行结果与命令关联才认领平台SUCCESS；否则保留UNKNOWN和人工观察，保持原参数与重复动作屏障。无串口分析设备时无法独立证明物理TX/RX波形；用户可协助语音和锁舌观察，但该观察不替代UART采集。上述是方案，不是对账已完成或主动关锁已通过。

**命令只读取证候选审查（2026-10-28）。** 增加显式构建选项 `--command-forensics`，仅在受认证运行日志中追加日志代际/总数/PENDING/UNKNOWN/UNKNOWN OPEN数量、隔离位与A2计数/末次值；A2长度不是1时将末次值标为不可用，日志不附原始业务载荷。诊断遇日志未就绪或数量超界拒绝输出；宿主覆盖正常/无效及隐私边界。`command-forensics-host-02/host-receipt.json` 完整通过；真实ARMCC候选应用SHA256 `540fe1a611207281bbd872cf9957667e4dbef87e0a74756ae5f798d13f7e4abe`，85528/86016字节，静态RAM32720/32768，栈峰值依旧未完成。它只能报告累计A2帧和隔离事实，不能证明TX电平、单次反馈归属或机械成功。

封存审查目标SHA256 `c90ff18bcdb3e352ff57b0fdd2430a8e618dca73f1006eec9c99d7c7046b03eb` 基于原历史布局3快照和新随机材料构造，保留4条历史UNKNOWN条目原字节；两条近期延时命令根据本轮平台原ID/参数/未知终态，使用设备域HMAC重建为UNKNOWN，独立实际C日志读取/摘要及完整目标校验通过（`command-forensics-target-review-01/journal-host-check.log`、`target-host-check.log`、`update-review.json`）。这六条均不被标为成功；两条为保守合成重建，既不证明之前的设备页原字节也不能保证其他未知新增状态完整。当前受保护板实时页未导出，其他快照后的测试数据可能丢失，负责人此前已允许丢失该范围；平台与本地受限回执保留。负责人重新连接SWD后执行专用受保护重建，`command-forensics-install-01/receipt.json` 记录103页和整片读回一致、sLib和FAP选项已设置；低级FAP须完整断电后生效。本候选尚待断开SWD、完整断电后读取运行诊断；未认领实板对账或主动关锁完成。

**受保护只读诊断安装及主动关锁实测（2026-10-28）。** 负责人接入SWD后按审查目标完成明确解除保护、整片写入及读回，再断开SWD完整断电上电；`command-forensics-install-01/receipt.json` 记录设置sLib与FAP选项，独立寄存器读回未在本次启动后执行。受认证平台日志同boot先见 `journal=118/6/0/6/1 taint=3 ack=0/0`，随后主/归档/溢出归零；这6条包括四条历史原字节及两条按平台未知命令重建条目，不能当成擦除前实时页。临时设置30后平台FAILED/EXECUTION_RESULT_UNKNOWN，负责人以密码手动开锁观察约30秒回锁；日志A2由0增至1、末次值0（`command-forensics-close-01/before-close-telemetry.json`）。该增量没有事务号，不能单独归因于某个命令。

第一次准备主动关锁时负责人反馈已自动回锁，未派发关锁；为增加反应时间发送一次临时120秒，平台仍未知。负责人随后确认手动密码开锁且尚未回锁，平台只创建一次closeLock `01a1807f-2e21-70f4-bdbb-e4a963356697`，单次派发后FAILED/EXECUTION_RESULT_UNKNOWN；负责人回顾此次主动关锁的机械/语音反应选择“无法确定”，不能认领物理正例。随后发送一次恢复5秒仍UNKNOWN，负责人首次回复“回锁了”未给出时间；随后在被动网络跟踪期间再次确认密码开锁成功、约5秒自动回锁，支持恢复原有行为，仍非参数读回或仪表计时。间隔日志A2计数2→3，但区间含close和恢复设置两条命令，不能归因；UNKNOWN日志8→10、taint仍3（`close-command.json`、`restore5.json`、`logs-after-close.json`）。未伪造SUCCESS，独立串口波形及真实机械关锁时间均未知；后续用户询问自动计时，需以被动MQTT来源时间和人工观察分别记录，不将平台接收时间等同锁舌边沿。

被动MQTT取证期间记录到隔离原件上报/补查及周期属性、日志，未捕获可确认属于这次密码开锁的可信时间事件；该隔离原件中锁控原始UTC为2023-12-27T10:50:33Z，未校时，不能用平台接收时间伪造动作发生时间，也不能直接把其归因于本次人工操作。原跟踪DPAPI封存、临时Broker跟踪已删除，摘要 `command-forensics-close-01/passive-timing.json`；负责人确认约5秒为人工观察而非软件计时。由于没有独立锁舌位置传感/可信关锁事件，现阶段不能自动精确计时实际机械回锁，主动关锁终态仍开放。记录在 `human-observation-summary.json`。

**执行与中断边界。** 操作前须核当前电源实测和设备/探针关联、真实端点健康、目标封存及旧口令可读，并完成针对F415解除sLib/FAP次序的专用执行器和错误注入；不能用只设置保护的旧执行器推断解除安全。执行器必须先可靠暂停并冻结看门狗，记录每个不可逆状态与超时，任何异常停止而非重试盲擦。解除可能造成整片擦除，在首次擦除之前，受保护UID全1只能作为不可读取的事实：擦除后再读取唯一UID与历史摘要比对虽能发现错误目标，**无法撤销已经发生的擦除**，因此不能把擦后比对当作擦前唯一身份验证。

擦除后须核实际保护和选项状态，按相同目标先置业务/应用等页、再元数据、最后Boot，逐页和整片回读；重新设置sLib/FAP并按手册要求完整断电后，才单独验收自主启动、平台连接与记录处理。中断在首次启动之前，只有能证明同一会话、目标与设备身份且无启动可能时，才允许基于实际读回规划续写；不能证明或可能已运行时，停止复用该目标的种子和计数，重新生成新随机材料及目标并重新审查。上述为待实现的方案，不等于现有硬件执行器、实板断电恢复或迁移已经通过。

## 2026-11-12 实板烧录前置与布局4目标审查

按负责人“测试设备、可直接烧录”的当轮授权继续实板步骤；本轮只做只读连接、一次通用内核复位/继续和离线目标构建，**未解除保护、未擦除、未写入Flash**。

| 四维判断 | 事实、限制与下一步 |
| --- | --- |
| 事实／SWD只读 | J-Link序列号历史值，VTref `3.691V`，CPUID `0x410FC241`；UOB=`0x03FFFFFE`、EPPS=`0xFFFFFFFF`、SLIB0=`8`、SLIB1=`0x1D03A073`，符合低级FAP+sLib保护。DHCSR=`0x01090001`含Lockup位；受保护Flash读回为0、UID三地址全FF。证据`hardware-01/readonly.log`、`protection-read.log`、`flash-probe.log`。 |
| 事实／复位尝试 | 以通用Cortex-M4执行一次`SYSRESETREQ`并`go`，日志`hardware-01/reset-go.log`；随后`192.168.1.142`仍ICMP不可达，Lockup未因此解除。未使用AT32专用加载器，未触发隐式解保护。 |
| 实施／目标构建 | 用历史安装目标`5c7a…`、当前源码重建的布局4 Boot`boot-current-01`（BIN/ABI与旧Boot一致）、应用`uart-diag-build-04`及既有公开配置/授时签名/工厂计划，生成`legacy-uart-target-01`：源布局3→目标布局4，目标SHA256 `60094694f6620f280e7fb1bfb89aedfcea6345a1ec6d21245eb147243dd7cefe`，应用SHA256 `492f785d…398e`，保留旧设备身份/凭据槽并换新配置密钥、种子和nonce。审查标非执行；不代表当前板实时页或身份已迁出。 |
| 实施／安装输入 | 旧目标DPAPI与sLib口令合并封存为`installed-target.dpapi`；安装入口预检已绑定旧目标SHA、目标SHA、Boot/应用和UID摘要，但在`check_endpoints`处停止：`192.168.1.99:18883/18884`未监听。当前主机IPv4为`192.168.1.128`，无管理员权限添加`192.168.1.99/24`次要地址。 |
| 缺失／下一步 | 需负责人完成：①给测试网卡临时添加`192.168.1.99/24`（或授权改用`.128`重新审查配置，后者不是现有目标可直接继承）；②完整断电重上电12V并确认SWD/Ethernet连接，解除Lockup；③确认锁具处于可断电测试状态。完成后再启动/核对TLS桥与签名授时入口、执行受保护重建，断电后从认证运行日志读取`uart=...`。当前不把SWD可连接、目标审查或安装预检当作烧录/验收通过。 |

**2026-11-12 受保护重建执行（.128端点）。** 负责人恢复DHCP后主机为`192.168.1.128`，未保留`.99`；为不改动设备身份/凭据，新增经审查的**仅Broker IPv4变化**路径：`compose`/`prepare_layout4_snapshot.py`只允许`ip`字段差异并记录新旧IP，`layout4_protected_update.validate_materials`同样只接受该已审查差异；新增目标/安装回归，相关10项测试通过。新目标`legacy-uart-target-128-01`目标SHA256 `150fd94175bd7467b16a62ce4876b99118585f69d96b2d3292bd78874532d156`，`endpointChange`为`.99→.128`，应用仍为`492f785d…398e`。

重建共执行两次，首败保留：首次误用历史基线`5c7a`的sLib口令，控制器返回`SLIB_MISC_STS=1`（`SLIB_PWD_ERR`）；RM明确该错误位在**下一次复位前**拒绝再写入口令，且当场只读确认UOB/EPPS/sLib均未改变、未擦除。随后执行一次通用Cortex-M4复位清除错误位（`MISC=0`），改用最后实际安装目标`c90f…`的封存口令重试；`install-uart-128-03`记录`passed=true`、`verifiedPageCount=103`、`fullReadbackMatches=true`、`slibEnabled=true`、`lowFapMustVerifyAfterPowerCycle=true`、`powerCycleRequired=true`。本片只完成写入/读回/保护设置，尚未做断电后保护读取、网络或平台验收；未提交、未推送。

台架服务已在`.128`启动：TLS桥`18883`（仅允许实板历史来源）和签名授时`18884`（160字节响应及签名校验通过）。证据：`install-uart-128-03/receipt.json`、`events.jsonl`、`hardware-06/reset-clear.log`、`services-128/`。

**2026-11-12 断电后实板与首条UART诊断。** 负责人断开SWD并完成12V断电重上电后，实板以DHCP地址`192.168.1.61`上线（MAC`70-19-88-8E-A8-24`与历史测试板一致），旧测试项目设备`jg_m01_replacement_13_board01`于`10:37:47Z`转ONLINE。认证运行日志连续收到新固件的UART分类字段：`10:37:55Z`为`uart=f17/h17/a0 fr=0 unk=0 crc=0 dir=0 len=0 sta=0 p8=1/1 p5=0 up=0 last=0/0/0@0`，`10:38:55Z`为`f76/h76`，`10:39:55Z`为`f135/h135`，`10:40:55Z`为`f194/h194`，`10:41:55Z`为`f253/h253`，`10:42:55Z`为`f312/h312`；期间无未知命令/方向/长度/校验/未知Path事件，Path8 Sta1/Sta2各1次且稳定。影子与属性历史同步更新（online=true、doorOpen=false、unlockCount=14、bleConnected=false，模型1.1.0；历史时间`10:39:25Z`）。断电后通用Cortex-M4只读连接被目标拒绝，与低级FAP生效一致；本轮未使用AT32专用加载器、未再次解除保护或擦写，也没有寄存器级FAP读数，故只认领“实板运行并拒绝通用调试连接”，不认领寄存器复核。

下一步：①请负责人在安全状态操作外壳检测开关（按住约2秒再松开，必要时重复一次），核对Path8 Sta1/Sta2计数是否递增；②继续等待0C等未知命令帧出现；③八命令/closeLock仍需旧项目平台权限或新身份迁移，当前新平台项目设备`jg_m01_platform_20261112`与实板旧身份不通用，不能用新项目API直接向本板下发命令。证据：`hardware-07/post-por-protection.log`、`services-128/`及上述运行日志。

**2026-11-12 旧项目命令与隔离实板结果。** 负责人授权测试数据增删后，在本地旧租户`01a13db2-9a83-7340-aba4-dcb82fb5d38e`内创建同口令测试账号`console-design-old-20261112@example.test`并以ADMIN加入旧项目`01a13db3-48f3-7706-84a1-113f4cba3d7b`，仅用于本机测试，未改其他账号或生产数据。通过正常API：
- `readDoorState` SUCCEEDED `{"doorOpen":false}`；
- `readFirmwareVersion` SUCCEEDED `{"networkVersion":"2.2.0-dev","controllerVersion":14}`；
- `readRelockDelay` SUCCEEDED `{"seconds":5}`。
- `setRelockDelay(6)` 于`10:51:20Z`受理、`10:51:20.725Z`收到ACK、`10:51:25.669Z`终态`FAILED/EXECUTION_RESULT_UNKNOWN`；随后独立`readRelockDelay`、恢复`setRelockDelay(5)`及再次读回均为`EXECUTION_RESULT_UNKNOWN`。运行日志同boot由`journal=117/4/0/4/1 taint=1 ack=0/0`变为`journal=121/6/0/6/1 taint=3 ack=2/0`，`a2=2`、末次A2值0；与既有“无事务号ACK/延时写超时隔离后续09回报”一致。未再重复发送，未认领参数已改或已恢复。

物理拆壳操作（按住2秒后松开，听到“锁壳已拆开”）使`p8`由`1/1`增至`2/2`，同时出现`fr=1`；运行日志`10:49:55Z`记录`uart=f725/h725/a0 fr=1 ... p8=2/2`。平台在`10:49:13Z`收到新隔离原件`01a1cf60-3bac-79fc-aabd-771acc378827`：96字节、模型1.1.0、原始秒`1703674426`（2023-12-27，未校时）、`time_quality=UNVERIFIED`，未生成今天发生的业务防拆事件；旧`tamperNotice=1`保持。此前`10:38:01Z`另有一条`01a1cf55-...`。存储日志同时显示main/archive/overflow计数为`0/339`、`0/26`、`0/6`，未观察到本地无效来源滞留；但受保护板当前页不可直接读回，不能把平台一条证据或计数为0扩大为逐条本地删除证明。证据：`platform/readonly-commands-20261112.json`、`platform/relock-delay-20261112.json`、`legacy-quarantine-live-01.json`、`uart-monitor-01.log`。

负责人随后手动密码开锁一次，观察约**5秒**自动回锁；这支持原5秒行为，但不能证明`setRelockDelay(6)`未生效或恢复命令已成功，平台参数命令仍保持UNKNOWN。源码事实：`tl_lock_control_observe`在`reply_taint & TL_CTL_TAINT_ACK`时直接忽略A2；当前`taint=3`，因此再发`closeLock`也不会把A2映射为成功，反而会新增未知记录。`openLock/closeLock`未再发送。下一步若继续命令动作，需先设计并审查“清空/维护命令日志”候选或新的干净日志目标；不能在当前taint下重复写或凭人工5秒观察改写命令终态。

**2026-11-12 清命令日志候选与连接失败。** 新增`--clear-command-journal`审查路径：仅清空0x1F800..0x20000命令日志两页，保留0x1F000..0x1F800来源队列、记录、身份/凭据；目标`legacy-uart-clean-02` SHA256 `5767e57bbf01861d1073586ce2a81ba4ec17a21415915e0ffeb9df305775aed2`，`commandJournalCleared=true`，源日志摘要`763376…6a05`，目标日志摘要`d0ff1b…c5b8`；目标/安装回归12项通过。安装前通用Cortex-M4连接被目标拒绝，改用AT32加载器仍报`InitTarget(): Failed to initialize DAP`，未发生擦除或写入，实板保持在线。该失败与负责人已按前一步断开SWD的现场状态一致；需重新接牢SWD后重试，不能把连接失败当作保护/目标问题或已执行重建。证据：`hardware-08/connect.log`、`hardware-09/loader-unsecure.log`、`install-clean-01`（未生成执行回执）。负责人重新接牢SWD后，通用Cortex-M4连接恢复（UOB=`0x03FFFFFE`、sLib启用、MISC=0），`install-clean-02`记录`passed=true`、`verifiedPageCount=101`、`fullReadbackMatches=true`、`slibEnabled=true`、`lowFapMustVerifyAfterPowerCycle=true`；目标`5767…`，命令日志清空标记为真。

**2026-11-13 第二次清日志复验与closeLock。** 第二次清日志目标`a9c907bf…ff11`（旧`5767…`，仅清命令日志）经`install-clean-03`写入101页、整片读回一致、sLib重新设置；完整断电后新boot `b0a7b733-456f-41de-b93d-08ce4a1c9891`于`00:46:47Z`上线，`00:47:48Z`日志`journal=0/0/0/0/0 taint=0 ack=0/0`，确认干净状态。随后在负责人观察下仅发送一次`closeLock`（命令`01a1d260-529f-7bc7-8afc-3f246d72d7e0`）：`00:48:10Z`受理、`00:48:10.767Z`收到命令ACK、`00:48:15.734Z`终态`FAILED/EXECUTION_RESULT_UNKNOWN`；`00:48:48Z`日志`journal=2/1/0/1/0 taint=1 ack=0/0`，**在干净状态下仍无任何A2帧**。这排除了历史taint/日志作为本次无A2的原因，指向锁控控制器未返回A2或TX链路/协议条件不满足。负责人现场观察为**完全无机械动作、无语音/咔哒声**；因此本次`closeLock`在当前状态（外壳拆开、防拆活动）下物理未执行或至少不可见，不能认领成功，也不重复发送。可能原因仍需区分：锁壳/防拆状态导致控制器拒绝、锁控控制器未接受该命令、TX链路未到达或缺少专用完成协议；需要PB6/PB7 UART TX/RX波形、厂商协议或固件TX计数诊断才能定因。证据：`install-clean-03/`、`platform/close-lock-clean2-20261113.json`。

**2026-11-13 声光命令单项复测。** 同一干净启动内按“一项一测、不批量连发”顺序：`cancelLockAlarm`平台UNKNOWN、无报警声；`setBuzzer(1)`平台UNKNOWN、设备ACK后约0.13秒返回未知、现场无声音；`playVoice(11)`平台UNKNOWN、设备ACK后约0.13秒返回未知、现场无语音。`readDoorState`在cancel后健康检查SUCCEEDED（门关），命令通道正常。三条均无专用完成回执，现场无物理动作，不能认领成功；未重复发送。此前批量测试中的一次短滴声未在单项复测重现，不能归因给setBuzzer或playVoice。

**2026-11-13 本轮收口（负责人决定D）。** 负责人选择到此收口：不再尝试新的密码/卡用户槽位、不执行恢复出厂、不再重复声光命令。当前实板运行`single-test-target-01`（`aa90e430…5ed0`，应用`door-confirm-build-04`，门磁确认严格合同），ONLINE、门关、回锁约5秒。剩余未验/阻塞：`registerPasswordUser`/`removePasswordUser`（200/123456归因不明，201/246810未生效；无用户表回读、无本地删除方式，123456可能是原有密码，用户200是否残留无法确认）、`registerCardUser`/`removeCardUser`（无测试卡）、`restoreFactory`（暂缓）、声光命令（UNKNOWN且无物理动作）。若需锁上用户表可确认，应通过厂商/恢复出厂维护流程并另行授权。本轮未提交、未推送。 同一干净启动内按“一项一测、不批量连发”顺序：`cancelLockAlarm`平台UNKNOWN、无报警声；`setBuzzer(1)`平台UNKNOWN、设备ACK后约0.13秒返回未知、现场无声音；`playVoice(11)`平台UNKNOWN、设备ACK后约0.13秒返回未知、现场无语音。`readDoorState`在cancel后健康检查SUCCEEDED（门关），命令通道正常。三条均无专用完成回执，现场无物理动作，不能认领成功；未重复发送。此前批量测试中的一次短滴声未在单项复测重现，不能归因给setBuzzer或playVoice。

**2026-11-13 单项复测cancelLockAlarm。** 清日志、断电重上电后，只发送一条`cancelLockAlarm`（命令`01a1d2f3-5680-777d-8674-b0dc0ef79886`）：平台`FAILED/EXECUTION_RESULT_UNKNOWN`、`acknowledgedAt=null`；随后只读`readDoorState`健康检查**SUCCEEDED**（门关），说明命令通道正常，cancel仍无专用完成回执。未收到可确认的报警声停止观察；不再批量连发或重复。该单条结果与之前批量中的UNKNOWN一致，不能认领成功；若需第二次验证须另行清日志。

**2026-11-13 测试密码用户登记/删除（归因未定）。** 用当前封存目标内设备密钥在进程内封装备用身份，登记测试用户ID200/密码123456：平台`registerPasswordUser`返回`EXECUTION_RESULT_UNKNOWN`；负责人随后用123456开锁成功并约5秒回锁。再发`removePasswordUser(userId=200)`，平台仍UNKNOWN；负责人再次用123456仍可开锁。由于登记前未先验证123456是否本来已存在、锁也没有用户列表回读，且登记/删除均无专用完成回执，**不能认领测试用户登记或删除成功**；123456可能是原有密码、锁可能忽略user_id或用了其他槽位。未重复发送，未再动其他用户；卡用户因无测试卡未测，恢复出厂按负责人要求暂缓。需要先确认123456是否为原有密码及可接受的临时测试用户清理方案，才能继续密码/卡用户命令验收。负责人确认无本地删除用户方式、123456是否为原有密码不确定，并接受临时测试风险。随后登记测试用户ID201/密码246810：平台UNKNOWN，负责人输入246810为**密码错误**，说明登记未实际生效或user_id/格式未被控制器接受；仅发送一次`removePasswordUser(201)`做清理，平台仍UNKNOWN，未确认删除。停止继续尝试其他用户ID，避免碰撞原用户；123456的身份仍未确定，用户200是否残留无法回读。卡用户因无测试卡未测，恢复出厂按负责人要求暂缓。

**2026-11-13 其余命令逐项实板测试（门磁确认候选）。** 当前严格门磁确认候选上继续：`readRelockDelay` **SUCCEEDED** `{"seconds":5}`；`setLockTime` **SUCCEEDED**；`setRelockDelay(6)` **SUCCEEDED**，负责人密码开锁实测约6秒；`setRelockDelay(5)` **SUCCEEDED**，实测恢复约5秒——说明本次控制器09读回正常，不能沿用早前UNKNOWN结论。声光组`cancelLockAlarm`、`setBuzzer(1)`、`setBuzzer(0)`、`playVoice(11)`平台均`EXECUTION_RESULT_UNKNOWN`；负责人只听到一次很短的“滴”声，**没有语音播报**；`cancelLockAlarm`没有可确认的报警声停止。短滴声的物理迹象不能精确归因到setBuzzer的1/0或playVoice，声光命令仍不能认领成功。剩余`registerPasswordUser`/`registerCardUser`/`removePasswordUser`/`removeCardUser`/`restoreFactory`需要专用测试密码/卡、测试用户和设备密钥封装材料；`restoreFactory`不可逆，缺清除范围和恢复方案不执行。

**2026-11-13 门磁确认合同严格实板通过（JT808式）。** 构建`door-confirm-build-04`（Flash84912/86016、静态RAM32736/32768、`TL_DOOR_CONFIRMATION`；在门磁确认构建下A2/Path1/旧远程路径不再完成OPEN/CLOSE），目标`ba682c459ccc1bff5f3309e9c11273a3680d49498c3d0c6fc00f9c948f08ec49`，安装100页读回一致。断电后门关基线：`openLock`命令`01a1d2e0-0c24-7fb0-bba0-d6cec055e4f0`于`03:07:40Z`发送，门磁变开事件`03:07:45Z`（sourceRecordId `01a1d2e0-1de3-760b-b6c2-531b83ce424c`），命令`03:07:45.594Z`**SUCCEEDED**，输出`{"unlockCount":20}`。门开基线：`closeLock`命令`01a1d2e0-4752-7695-aca4-6e6664df4ba3`于`03:07:56Z`发送，门磁变关事件`03:07:57Z`（sourceRecordId `01a1d2e0-4cfb-7ee8-920b-b7ee4843a1cb`），命令`03:07:57.613Z`**SUCCEEDED**，输出`{}`。两条成功均在A2/Path1被禁止完成的前提下由门磁跃迁驱动；9秒窗口覆盖人工操作与约1秒门磁消抖。宿主`door_confirmation_vectors`通过（基线方向、9秒新鲜跃迁、事件耐久、ACK/Path1-only、迟到跃迁均覆盖）。此前`door-confirm-build-03`在`02:57:39`的SUCCEEDED保留原回执，但当时A2/Path1未禁用，不能作为纯门磁合同证据；严格结论以build-04为准。完整宿主套件仍有既有TLS/MQTT间歇EOF/超时（首败保留），不归因本功能。剩余：门磁跃迁是厂家确认依据，不是独立锁舌位置传感；命令输出schema未变，未显式附commandId；平台命令与门磁事件仍按时间和来源ID核对；长稳、其他11命令、身份迁移和新模型版本开放。证据：`door-confirmation-strict-live-01.json`、`install-door-confirm-03/`、`host-door-confirm-03/door-confirmation-vectors.log`。

**2026-11-13 门磁确认合同实板首测（基线拒绝）。** 门磁确认候选`door-confirm-build-02`（Flash84976/86016，RAM32736/32768）装入后，门关、在线时发送`openLock`：平台受理后设备回复`STATE_UNAVAILABLE`，未发送UART/未完成命令。随后只读`readDoorState`返回`{"doorOpen":true}`、`readFirmwareVersion` SUCCEEDED，证明心跳已知、门磁在命令到达时已是**分离/门开**，不符合“开锁须门关基线”，新合同正确拒绝。负责人当时看到指令后提前分离了磁铁；正确顺序应为**命令下发时门保持关闭，等门锁实际打开后再分离磁铁**。该次拒绝不是门磁确认完成失败，也不产生taint/伪成功；待门重新贴合后按正确时序重试。

**2026-11-13 JT808顺序实板事件验证。** 清日志boot `journal=0/0/0/0/0 taint=0`后按JT808顺序：`02:43:06Z`发送`openLock`，`02:43:10Z`平台记录`doorChanged doorOpen=true`，`02:43:13Z`记录`doorOpen=false`；命令终态仍UNKNOWN。这是一次有效的“开锁命令后门磁变开”事件验证：门磁事件源真实可用，但AT32固件没有把该跃迁关联到命令成功。关锁顺序：`02:44:01Z`门开基线（doorOpen=true），`02:44:09Z`发送`closeLock`，但门磁变关事件到`02:44:41Z`才出现，已超过10秒命令窗口；随后`02:44:42Z`再次发送时门已关、`02:44:46Z`又变开，时序不具备有效关锁确认。结论：门磁事件源已证实，缺的是AT32的JT808式“新鲜基线+唯一在途命令+方向匹配门磁跃迁”确认合同；继续靠人工抢时序不足以形成平台SUCCESS。

**2026-11-13 JT808测试顺序对照（负责人指定资料）。** 查阅`jagonzn-device-sdk/jt808/jt808.md`及归档jagonzn的`Jt808DoorContactConfirmation`/测试：JT808 0x0200用门磁状态和上报原因（1=开锁上传、2=关锁上传）；`Jt808DoorContactConfirmationTests`要求**开锁**为“门关基线→下发unlock→门磁变开(reason1)”成功后，**关锁**为“门开基线→下发lock→门磁变关(reason2)”，ACK仅独立事实，不允许单凭ACK完成。JT808文档并明确“关锁通常手动进行，主机主动关锁大多没有实际作用，只用于异常时复位电机”。对照AT32：此前`openLock`后未开门（门磁保持贴合）、`closeLock`门磁分离后未在命令窗口内重新贴合，缺少门磁跃迁，平台UNKNOWN符合该合同；当前AT32固件/模型也没有JT808式“门磁跃迁+唯一在途命令+新鲜基线”的命令完成关联，仍只用A2/Path1。该对照把缺口从“控制器无A2”进一步定位为**AT32缺少门磁确认合同**；close的正常物理关锁应由关门/门磁贴合完成，远程close不应作为常规关锁验收。下一步应先在正确顺序下验证物理/事件，再决定是否移植JT808式门磁确认（需固件/平台合同，不能单凭A2或人工观察伪造SUCCESS）。

**2026-11-13 门关锁开状态下closeLock（30秒窗口，有效前置）。** 回锁延时设为30秒并经负责人实测确认后，清日志boot `journal=0/0/0/0/0 taint=0`。负责人先密码本地开锁并**保持门磁贴合不动**（门关、锁舌缩回），`02:16:19Z`发送一次`closeLock`（命令`01a1d2b1-06b0-799f-a657-53e5ebe42623`）：`02:16:20.093Z`命令ACK、`02:16:25.047Z``FAILED/EXECUTION_RESULT_UNKNOWN`；`02:16:54Z`日志`journal=2/1/0/1/0 taint=1 ack=0/0`，无A2，`unlockCount`保持17。此前A/B在5秒窗口内的操作超时，结论无效；本次为门关、锁开、taint=0、30秒窗口的有效前置，仍无A2。负责人确认锁舌保持缩回，直到约30秒自动回锁才伸出；即`closeLock`在该有效前置下**无物理动作**，远程close命令未执行，实际关锁由门磁贴合/关门或自动回锁完成。`02:18:25Z`发送`setRelockDelay(5)`恢复（平台UNKNOWN，待人工确认约5秒）。close命令与控制器接受/回包/协议仍需UART TX/RX或厂商资料定因，不再重复擦写测试。

**2026-11-13 A/B时序无效（负责人纠正）。** 负责人指出5秒自动回锁窗口内无法完成“分离约2秒再贴合”；实际操作已超过5秒，`closeLock`发送时锁已自动回锁。因此B（分离保持）和A（先贴合）两次`closeLock`结果均不能作为closeLock接受/拒绝、A2或物理动作的有效证据，只保留为错误时序下的观察。正确测试须先把回锁延时设为30秒并人工确认，再清日志执行A/B；openLock物理成功、setLockTime SUCCEEDED、TX诊断`tx=3/31 ack=2/0`等独立证据不受影响。

**2026-11-13 B顺序closeLock（门磁分离保持）。** 恢复为正常`uart-diag-build-04`后，干净boot `journal=0/0/0/0/0 taint=0`；负责人密码本地开锁（`unlockCount` 16），立即分离门磁并保持，`02:06:59Z`发送一次`closeLock`（命令`01a1d2a8-7b7d-745e-aeb7-6d6b821bf3bd`）：`02:07:00.161Z`命令ACK、`02:07:05.122Z``FAILED/EXECUTION_RESULT_UNKNOWN`；`02:07:55Z`日志`journal=2/1/0/1/0 taint=1 ack=0/0`，**无A2**，`unlockCount`保持16。负责人当时保持门磁分离；机械/语音结果待补充。B顺序在本地开锁、taint=0、门磁分离保持下仍未获A2；A顺序（分离2秒→先贴合→再发closeLock）尚未测试。

**2026-11-13 负责人补充closeLock前置（门磁周期）。** 负责人明确：远程开锁看到锁舌缩回后，应立即**分离门磁约2秒再贴合**；只有门磁分离过，才可以下达`closeLock`。此前多次`closeLock`均在门磁未完成该开合周期时发送，不能作为命令接受/拒绝或控制器A2的有效验收。还需确认精确时序：是“分离2秒→先贴合→再发closeLock”，还是“分离2秒→保持分离发closeLock→之后再贴合”。另外，平台远程`openLock`会留下UNKNOWN/`taint=1`，会按现有代码忽略后续close A2；若目标是平台close终态，宜用本地密码开锁保持`taint=0`，再完成门磁周期后发closeLock；若只看物理动作，则可用远程openLock后按周期发closeLock。该前置为负责人现场操作合同，不是已验收结论。

**2026-11-13 TX诊断与setLockTime。** 装入`tx-diag-build-01`（日志新增`tx=frames/bytes txl=cmd/len@tick16`，不载荷）并干净启动后，`01:49:43Z`发送`setLockTime`：平台**SUCCEEDED**（ACK `01:49:45.118Z`、完成`01:49:45.600Z`），说明锁控时间同步链路可用。随后`openLock`：`01:49:46Z`发送，负责人确认**锁舌缩回、远程开锁成功、5秒后伸出**，平台仍UNKNOWN；再`closeLock`：`01:49:54Z`发送，平台UNKNOWN。`01:50:26Z`日志`journal=6/3/0/2/1 taint=1 ack=2/0 tx=3/31 txl=2/9@50554`：固件确实发送了三帧，最后一条为关锁命令（UART02，长度9），控制器返回**两个正A2**；`closeLock`的A2被前一条`openLock`留下的`taint=1`在`tl_lock_control_observe`处忽略，因此平台终态无法完成。该结果证明close命令的TX和控制器A2均存在，先前“无A2”是特定状态/无前置开锁下的观察；当前缺口是**openLock UNKNOWN后的ACK隔离**与openLock的Path1完成关联，不是close帧发不出去。下一步正确测试：干净日志→setLockTime→本地密码开锁（不经平台，避免openLock taint）→5秒窗口内发一次closeLock，观察taint=0时A2能否映射SUCCESS。证据：`platform/tx-diag-commands-20261113.json`、`install-tx-01/`、上述运行日志。

**2026-11-13 锁已打开时closeLock仍无动作（最终）。** 在`setRelockDelay(30)`经人工开锁确认实际约30秒后，第七次清日志目标`1b59b8ed…6586`干净启动`journal=0/0/0/0/0 taint=0`；负责人先用**密码本地开锁**（不经过平台）并确认锁保持打开，随后`01:34:30Z`仅发送一次`closeLock`（命令`01a1d28a-bf77-79f1-ab8d-33acb82c8fc0`）：`01:34:32.117Z`命令ACK、`01:34:37.077Z``FAILED/EXECUTION_RESULT_UNKNOWN`；`01:34:53Z`日志`journal=2/1/0/1/0 taint=1 ack=0/0`，无A2。负责人观察锁一直保持打开，直到约`01:35:00Z`（30秒）自动回锁伸出，**closeLock没有提前动作**。至此在锁确实打开、命令日志干净、无平台开锁taint的正确前置下，`closeLock`仍无物理动作/无A2，不能归因于前置状态或历史taint；与`openLock`的物理成功/A2形成对照，问题集中在close命令的TX/控制器接受或协议条件。`01:36:12Z`发送`setRelockDelay(5)`恢复，平台仍UNKNOWN，但此前30秒设置已被人工观察证明实际生效；负责人随后密码开锁确认自动回锁恢复到约**5秒**。证据：`platform/close-lock-local-open-20261113.json`、`platform/set-relock-30-20261113.json`、`platform/restore-relock-5-20261113.json`。

**2026-11-13 正确顺序首次openLock（物理成功、平台未知）。** 门磁贴合/门关好、干净boot `fd1a625f-…7bd3`（`journal=0/0/0/0/0 taint=0`）后，`01:26:29Z`发送一次`openLock`（命令`01a1d283-6883-7e5a-bc5b-a3ad0323fa91`）：`01:26:31.435Z`命令ACK、`01:26:36.231Z`平台终态`FAILED/EXECUTION_RESULT_UNKNOWN`；`01:27:17Z`运行日志`journal=2/1/0/1/1 taint=1 ack=1/0`，**A2已收到且末次值0（正A2）**；`unlockCount`属性在`01:27:06Z`由14增至15。负责人现场确认**远程开锁成功，约5秒后自动回锁**。结论：当前候选的远程开锁物理动作成功，A2也到达；平台终态仍UNKNOWN，说明固件/平台缺少A2到业务完成（Path1/来源关联）的映射，不能把A2或人工观察直接改写为平台SUCCESS。`openLock`的物理正例与平台终态分别记账；`closeLock`仍需在锁实际打开且未自动回锁的窗口内测试。证据：`platform/open-lock-first-20261113.json`、`door-magnet-monitor-01.log`、上述运行日志。

**2026-11-13 门磁基线（负责人观察）。** 仅操作门磁、不发平台命令：分离门磁时平台`doorOpen=true`，锁舌无动作；重新贴合时`doorOpen=false`，锁舌明显伸出并伴随声音。说明门磁是门态输入，关门时锁舌自动伸出；分离本身不驱动开锁。此前在门已关、锁舌已伸出状态下反复发送`closeLock`，缺少可执行的状态变化，不能作为`closeLock`功能验收。正确顺序应为：门保持关闭（门磁贴合）时先发`openLock`观察锁舌缩回，成功后再发`closeLock`观察伸出。当前仍有1条UNKNOWN/`taint=1`，需再次清日志后才能做这一正确顺序的首个命令测试。证据：`door-magnet-monitor-01.log`、`ts_property_point_internal`门态点`01:22:44Z=true`、`01:22:54Z=false`。

**2026-11-13 测试方向纠正（负责人）。** 负责人指出前述`closeLock`复验的物理前置错误：①之前让负责人按住的是**锁壳分离报警器**，只对应防拆/Path8，不是开关锁触发器；②没有先开锁就直接发`closeLock`，锁可能本来就在关锁状态，控制器无动作/无A2是合理结果；③正确的开关锁物理操作是**门磁贴合=关锁、门磁分离=开锁**。因此，前述多次`closeLock`尝试的原始日志保留，但**不再作为closeLock功能、控制器A2或TX链路的有效验收**，只记为“错误前置条件下的观察”；`p8`/防拆和隔离原件证据不受影响。后续须先用门磁分离/贴合建立真实开锁/关锁状态，再确认平台命令与门磁动作的分工和发送时点；在负责人确认顺序前不发送开关锁命令。

**2026-11-13 明确合壳确认后closeLock（最终复验）。** 第五次清日志目标`fc239565…d1a0`写入101页、读回一致、sLib设置；断电后boot `30766c43-cbec-48cd-800c-1030efe5e592`于`01:02:09Z`上线，`01:02:17Z`日志`journal=0/0/0/0/0 taint=0`。负责人先按住外壳并明确回复“按住了”，5秒后`01:02:52Z`仅发送一次`closeLock`（命令`01a1d26d-c6bb-7a54-a5fd-3c983aa418f7`）：`01:02:53.360Z`命令ACK、`01:02:58.310Z`终态`FAILED/EXECUTION_RESULT_UNKNOWN`；`01:03:17Z`日志`journal=2/1/0/1/0 taint=1 ack=0/0`、`p8=1/1`，同一boot未复位。至此在锁控串口重插、干净日志、发送前明确合壳三种条件下，`closeLock`仍无任何A2；负责人随后确认**完全无机械动作、无语音/咔哒声**，同一boot未复位。该次按“无A2、无动作、无复位”登记，不能认领主动关锁；问题范围收敛到锁控控制器接受/回包或TX链路/协议，不再是历史taint、日志或合壳时机。未重复发送。时间均为UTC；`01:02:52Z`对应本地UTC+8的`09:02:52`。证据：`install-clean-06/`、`platform/close-lock-hold-confirmed-20261113.json`。

**2026-11-13 锁控串口重插后closeLock。** 负责人重新插拔锁控串口线后心跳由`f0/h0`恢复至`f24/h24`。第四次清日志目标`eee581ec…30dd`写入101页、读回一致、sLib设置；断电后boot `235c5352-7f6d-44c3-8bdb-df54b6410664`于`00:57:43Z`上线，`00:57:44Z`日志`journal=0/0/0/0/0 taint=0`。`00:58:03Z`发送一次`closeLock`（命令`01a1d269-5fa6-73f1-8b30-8268832f1b44`）：`00:58:04.833Z`命令ACK、`00:58:09.789Z``FAILED/EXECUTION_RESULT_UNKNOWN`；`00:58:43Z`日志`journal=2/1/0/1/0 taint=1 ack=0/0`、`p8=1/1`，仍无A2，且同一boot未再复位——上次复位更可能来自松线/供电，而非命令本身。负责人“按住了”的回复在命令发出之后，日志`p8=1/1`未显示发送窗口内发生合壳/Path8变化，因此本次“合壳保持”条件未在发送时成立；不能据此判定合壳对closeLock无效。未重复发送。证据：`install-clean-05/`、`platform/close-lock-shell-held-secure-20261113.json`。

**2026-11-13 合壳保持下closeLock与复位。** 第三次清日志目标`a3dfdee9…d9aa`写入101页、读回一致、sLib设置；断电后boot `b541f627-…d2db`于`00:52:18Z`上线，`00:52:27Z`日志`journal=0/0/0/0/0 taint=0`。负责人按住外壳保持，`00:52:41Z`仅发送一次`closeLock`（命令`01a1d264-7418-7ba3-a3eb-cbf75c7ba17c`）：`00:52:41.548Z`命令ACK、`00:52:46.507Z`终态`FAILED/EXECUTION_RESULT_UNKNOWN`。随后实板在`00:53:14Z`重新上线，产生新boot `6e50a7bc-143e-4937-869a-2a421ca2c67c`；`00:53:22Z`日志为`journal=2/1/0/1/0 taint=1 uart=f0/h0`，说明**命令后发生了一次重启**，旧命令日志UNKNOWN被保留，UART计数从零开始，仍无A2。该复位原因未定（固件/锁控/供电/看门狗均未证明），不能把“重启”当作关锁成功或纯协议拒绝；现场机械/语音观察待负责人补充。未重复发送。证据：`install-clean-04/`、`platform/close-lock-shell-held-20261113.json`、`hardware-14/connect.log`。

**2026-11-12 清日志后首启与closeLock。** 完整断电重上电后新boot `fd629468-ce9e-419f-8f3b-12daeac8d15e`于`11:15:16Z`上线，首条日志`11:15:25Z`为`journal=0/0/0/0/0 taint=0 ack=0/0`，确认命令日志与taint已清空；来源归档仍为`archive=7/19`，UART诊断`f83/h83/a0`、`p8=1/1`。随后仅发送一次`closeLock`（命令`01a1cf78-a6a3-752f-b522-526fde1f2fba`）：平台`11:15:53.122Z`受理、`11:15:54.386Z`收到命令ACK、`11:15:59.334Z`终态`FAILED/EXECUTION_RESULT_UNKNOWN`；`11:16:25Z`运行日志为`journal=2/1/0/1/0 taint=1 ack=0/0`，即**没有收到任何A2帧**，固件按5秒超时记UNKNOWN并新增taint，不是A2映射失败。未重复发送。锁具机械/语音结果待负责人观察；在观察前不认领物理关锁，也不把命令ACK或平台UNKNOWN当成功/失败。

## 2026-11-12 UART未知协议诊断接线（DEV-R01）

本片只处理[2026-10-22有限清单](#代码与输入复核及有限剩余清单2026-10-22)中唯一可独立完成的固件代码余项；不连接设备、不烧录、不复位、不下发命令。源码基线为主仓 `5648dc2f` 加本轮本地修改，产物在忽略目录 `.private/at32-validation/continuation-20261112/`。

| 四维判断 | 事实、推理及限制 |
| --- | --- |
| 事实／缺口复核 | 2026-10-28后的源码已有存储银行诊断、栈水位和命令取证，但`capture_uart`仍只保留总解析错误、最近有效心跳和A2摘要；未知命令、方向、长度、校验及未知Path/Sta没有可读取的分类。该缺口未被后续记录补齐，也不是PC离线分析器能代替的板端入口。 |
| 实施／固定分类块 | UART解析（`jagonzn-device-sdk/at32/src/jagonzn_lock_uart.c`）维护`tl_board_uart[16]`：有效帧、心跳帧、组帧错误、末次有效心跳计数/UTC/BLE、末次观察Path\|Sta、A2帧与末次值、校验/方向/长度错误、未知命令、心跳状态错误/未知Path、Path8 Sta1/Sta2、Path5、09/0A帧、末次未知命令/长度/校验结果/tick。16位分区饱和计数，不保存任何帧负载、密码或卡号；解析器单写者、无控制副作用。原`capture_uart`对有效帧`[0]`的重复自增已改为解析器单点计数。 |
| 实施／读取入口 | 新增显式构建选项`--uart-diagnostics`，只在同时启用`TL_STORAGE_DIAGNOSTICS`时生成`-DTL_UART_DIAGNOSTICS`；复用受认证低频运行日志新增`uart=...`字段，不新增云端接口、不写业务页、不扩大保存窗口。Path0/Sta0按已核实空闲心跳处理，不计未知；Path8/Sta1与Path8/Sta2分开计数；Path5单列；未知Path/Sta只记分类，不生成开锁、防拆或恢复事件。 |
| 验证／宿主 | `host-uart-diag-09/host-receipt.json`通过：UART分类向量、一次性OPEN覆盖向量、存储/命令/栈/UART组合诊断、运行层、TLS/MQTT及现有门磁/命令/上行向量全部通过；`uart_cases`18项。Python工具测试301项通过（`python-unittest-final-02.log`）。首次`host-uart-diag-03`为测试自身断言错误，修正后通过；`host-uart-diag-04`出现既有`command_client_cases.py`间歇失败（`unexpected MQTT packet header=c0`/client timeout），原件保留，不据此关闭客户端稳定性。 |
| 验证／真实ARM | `uart-diag-build-04`使用ARMCC 5.06u6/build750、固定BearSSL、布局4 Boot ABI、真实保护供应、关门电平1、`compact-code`+`multifile`；应用85868/86016、静态RAM32752/32768（含8KB栈），AXF/HEX/BIN一致，BIN SHA256 `492f785d366e37b5d73fb9dccb4dfec76100747abcbf7ed23daf6c9dd215398e`；`notFlashable=true`，未烧录、未接实板。ROM余148、RAM余16字节，后续任何新增都必须重新核容量；运行栈峰值仍未验证。 |
| 实板与服务 | 测试板`192.168.1.142`本轮ICMP无响应；本机8080/5432监听，1883/18883/18884未监听。未连接、复位、烧录、解除保护或下发锁控命令，未把历史实板回执继承为本候选资格。 |
| 缺失／结论 | DEV-R01的软件分类诊断与真实ARM链接闭合只签软件；实板读取、未知Path/Sta（含Sta2/0C）的真实语义、Path5开锁合同、八命令终态、电池来源、异常重启及栈峰值仍开放，须按各自协议/现场证据验收。 |

**建议1/2/5边界。** 测试板`192.168.1.142`复测仍为ICMP目标不可达，且本轮未取得新的烧录/复位明确授权，因此没有安装UART诊断候选或读取实板日志；新建的平台类型/设备/凭据不代表设备在线。八命令与closeLock仍缺厂商锁控协议、串口TX/RX波形和机械观察，Path5仍缺蓝牙开锁合同；这三项保持ACCEPTED/UNKNOWN或未适配，不以平台对象存在或历史ACK代替。隔离后端已按建议3修正测试计数并重跑6/6；文档固定原件CRLF已按建议4修复，完整文档门禁仍停在动态Flyway检查。

本轮`git diff --check`通过。仓库文档门禁首次被`jagonzn-service/src/main/resources/META-INF/licenses/`下4个固定原件的Windows CRLF阻断；核对工作区与HEAD仅换行不同后，将目录固定为`eol=lf`并恢复LF字节（内容摘要与HEAD一致，未改冻结清单）。修正后`verify-docs.py --base-ref HEAD --policy-only`通过（`verify-docs-policy-05.log`）；完整`verify-docs.py --base-ref HEAD`仍在既有动态Flyway/全量classpath检查处失败（`verify-docs-04.log`），该失败不是本轮文档或SDK改动，未认领完整文档门禁通过。

**一次性OPEN覆盖边界补验。** 本地已存在但此前文档未登记的`open-override-build-02`、`open-override-boot-01`和`open-override-target-04`保持不变；其目标审查`executable=false`、未安装。本轮新增一次性OPEN覆盖宿主向量（`jagonzn-device-sdk/at32/tests/open_override_vectors.c`），验证`TL_TEST_OPEN_OVERRIDE`下仅允许一个新ID越过单条历史OPEN、同一启动再次新ID被拒绝、重启后覆盖入口关闭；该实验选项不改变生产默认`PREVIOUS_OPEN_UNRESOLVED`，也不能把已有构建/目标审查认领为实板动作或故障恢复通过。

对照基线为[原工程功能与上下行清单](JG_M01.md#原工程功能与上下行清单)和[新板13上下行全量测试计划](JG_M01.md#新板13上下行全量测试计划)。初次环境复核为2026-10-16快照，后续2026-10-19实物外壳开关对照单列在下方；各自均不是持续监控结果，历史测试仍按所属候选和环境解释。文档迁移与现场来源补证不代表已经实现防拆上报、恢复服务或通过平台闭环。

以下代码复核基于其注明的候选及当时工作区；本地后续权限策略及自主引导开发以本页最新执行裁决和后续记录为准，旧审查不代表当前工作区仍未实现。
当前执行顺序已由负责人改为**先设备最小调通，再推进SDK开发**，见原 SDK 顺序与最小闭环（安智云（jagonzn-service） `jagonzn-device-sdk/docs/README.md#先设备调通再推进SDK2026-10-22`）。下列是已完成的审查及有限余项，不自动成为先开发/扩工具指令；真实调通暴露的阻塞仅在原功能最小修复。本轮只登记顺序，没有实物操作。

**2026-10-26当前实板进展：**片内保护候选已按后文绑定目标安装，保护前整片读回一致，sLib数据CPU读取和低级读保护寄存器核对通过；完整断电且不接J-Link后，已自主完成配置恢复、签名授时和TLS/MQTT上线，属性历史/影子更新、三项只读查询成功。原“保护执行未核定、板端18883/18884未监听”两项已有本轮回执，不再列为等待授权。非默认选项字段的保护恢复、长期稳定性/资源寿命及旧来源补报回收仍不继承完成；完整事实及首败保留在文末安装条目。

旧来源核对已进一步明确：安装前保留镜像为主队列2、隔离9/9、溢出0；11条原时间均在2023年，平台对应33个消息ID没有入库事实。隔离上报/业务回执通道尚未实现，不能宣称旧来源已自动回收；后续代码项为R05-S1“隔离来源原始证据上报与确认回收”，详见文末本项核对与开发验收安排。

## 代码与输入复核及有限剩余清单（2026-10-22）

本次只查阅当前源码、默认调用方、模型和既有回执，观察主仓`83ce3463 + 已有dirty`；不连接设备/串口/J-Link，不烧录、重启、下发命令或启动服务，不运行SDK业务测试或构建。本节取代下方旧表把防拆通知写成未实现、把合壳自动恢复列为P0、把所有命令笼统写成“仅待实物”的现行含义；原日期、失败与候选结果仍保留。ESP32见对应复核（安智云（jagonzn-service）平台 `ESP32.md#代码与验证边界复核2026-10-22`）。

### 已实现核减

| 原归属 | 本次核减的有限软件 | 实际入口/消费者及证据边界 |
| --- | --- | --- |
| DEV-R01基础解析 | ~~有界串口拆包、方向/长度/校验及心跳解析，PC离线未知帧摘要~~ | UART解析（`jagonzn-device-sdk/at32/src/jagonzn_lock_uart.c`）、PC诊断器（`jagonzn-device-sdk/at32/tools/native_uart_diagnostic.py`）；PC抓取窗口不是逐帧时间，现有诊断不泄露任意负载 |
| DEV-R02当前防拆 | ~~Path8发生来源、耐久上行、模型/规则及单事故人工ACK/CLEAR和Console读取~~ | 板端帧入口（`jagonzn-device-sdk/at32/src/jagonzn_board_main.c`）→runtime_frame（`jagonzn-device-sdk/at32/src/jagonzn_lock_runtime.c`）→属性/事件编码（`jagonzn-device-sdk/at32/src/jagonzn_lock_uplink.c`）；R02-MANUAL及R05-S1指定实板回执保留，不重做通知或自动清警 |
| DEV-R04/06基础命令 | ~~15命令入口、13种UART操作计划、资格/参数校验、密文解析、持久意图/未知屏障和已有专用结果分支~~ | runtime_command（`jagonzn-device-sdk/at32/src/jagonzn_lock_runtime.c`）、control_plan/observe（`jagonzn-device-sdk/at32/src/jagonzn_lock_control.c`）、封装（`jagonzn-device-sdk/at32/src/jagonzn_lock_seal.c`）；编码不是全部动作成功，八类终态限制见下表 |
| DEV-R05既定PC路线 | ~~RAM配置/资格、PC辅助置备、可信时间/熵输入、重连及本地复位原因保留~~ | `main`明确等待`tl_ram_config.ready`；config合同（`jagonzn-device-sdk/at32/src/jagonzn_client.h`）注明复位后重新置备，`tl_client_time/update_clock`按已置备UTC和单调tick推进；这是现有PC路线，不是自主冷启动实现 |
| R05-S1耐久与业务确认 | ~~主队列/隔离/溢出、自动业务确认、原ID丢确认补查及满载搬移~~ | `runtime_poll`→`tl_client_query_receipt`→平台`UplinkReceiptQueryHandler/Service`→`runtime_receipt`→完整来源确认后删除；PUBACK不删来源。各9槽/8页布局及首轮失败不变，丢确认实板仍待验 |
| DEV-R06工程 | ~~构建/包/布局检查、PC/J-Link备份恢复及受控升级工具~~ | 源码和布局3原回执复用；不是签名OTA、全候选资源峰值或实物中断恢复通过 |

### 仍缺代码的有限项

| 原归属／唯一代码项 | 当前事实与缺口 | 有限完成条件 |
| --- | --- | --- |
| ~~DEV-R01／固件必要未知协议诊断接线~~（软件已补齐，实物另验） | ~~`capture_uart`只保留总解析错误及最近有效心跳/ACK摘要；`runtime_frame`对未知命令/Path部分分支直接返回，未将方向/命令/长度/校验类别、未知Path/Sta、计数/溢出和观测tick连成可读取的固件诊断。PC分析器不能代替板端入口；它按旧闭集把Path8也归未知，不应据此否定已实现防拆~~ 2026-11-12已补固定分类计数并接入受认证运行日志，见[本片回执](#2026-11-12-uart未知协议诊断接线dev-r01) | 在原入口补固定大小、无原始负载/秘密、无控制副作用的分类计数和末次元数据，接入既有本机读取入口；区分已核Path8发生与仍未知Sta2/0C语义，保留旧诊断版本/原件，不扩大保存窗口。必要离线反例和实际目标编译闭合后只签软件，实物另验；不建设云端诊断平台 |

**本次可独立补齐的确证代码余项为上面1组。** 下表另有协议前置下的代码适配余项，不能把它们写成软件全完或立即盲改。所有归属沿用R01～R06，不为本次检查新增切片/SQL/ADR编号。

### 硬件协议与故障输入不足

| 原归属／有限问题组 | 已有实现与真实缺失 | 解除条件及解除后工作 |
| --- | --- | --- |
| DEV-R04/R06／八类命令完整结果 | `cancelLockAlarm/setBuzzer/playVoice/registerPasswordUser/registerCardUser/removePasswordUser/removeCardUser/restoreFactory`均已有入口/编码；`control_observe`返回RECEIVED后，`observe_command`只记持久UNKNOWN，不调用`finish_command`。因此业务成功终态适配未齐；部分原模型明确无反馈保持ACK，这是正确拒绝虚假成功，不是应当放宽的错误 | 先提供每类真实完成/失败来源及关联规则，允许值/语音表、专用测试用户/卡、出厂清除范围和恢复入口。存在可信来源后补原八分支的适配/关联及必要低层反例；无来源就保留ACK/UNKNOWN和明确支持边界，不能仅凭A2/停响/人工清警造SUCCESS；本轮不试卡、不恢复出厂 |
| DEV-R04-A／主动关锁失败 | UART02 `[1,0]`编码和正A2分支已在，旧实物为无回包/UNKNOWN且无动作；只有RX心跳不能证明TX到达、控制器当前命令合同或机械条件。未定位可认定的具体发送代码缺陷 | 需要同候选TX→控制器RX/电平/供电、允许条件、专用应答及机械观察的对应证据或厂商协议；明确触发分支才修所属代码。保留旧首败，不通过改超时/换ID连发补资格 |
| DEV-R03／电池与供电 | 当前板端没有实际ADC初始化/采样/标定和电压/SOC/供电字段；旧固定数值不是真实来源，当前心跳也不含电池。这是有条件开发，不是仅待测试 | 先取得采样板/引脚/分压/电源接线、仪表/标定、电池化学体系与SOC曲线、独立充电状态来源；然后才补选定字段的采集/有效性/上报/模型及消费者。没有来源不补0或把DC当充电；当前无电池项不默认升级为整锁V1硬前置 |
| DEV-R06／蓝牙Path5来源 | `runtime_frame`只转换Path1～4/6/7和特许Path8；`uart_record`显式排除Path5，`uplink_record`也没有BLE开锁来源分支。不能把`bleConnected`属性当蓝牙开锁事件，来源适配尚未实现 | 先核Path5与实际开锁的关系、来源时间/唯一性及权限/隐私合同，再补耐久记录→MQTT事件→实际消费者与必要低层。缺测试卡/蓝牙资料保持未交付，不改未知映射求通过 |
| DEV-R05／异常重启和跨会话时间故障 | 本地保留RCC原始复位位、调用位置、tick及上次热启动摘要；当前`tl_client_time`非推进读取和周期update已有实现。缺少同候选故障时点/寄存器/网络/电源关联，不能用旧回退现象直接断言当前时钟函数仍错 | 取得具名首败对应候选、复位寄存器/调用位置、供电与tick先后；只修被证实分支。无事实继续保留未解决故障，不无限扩建诊断或重复跑长稳；本轮不采实物 |

以上5组是输入/根因账，其中八命令、电池、Path5明确含条件代码余项；输入成立后才冻结实际实现，不计作本次已可执行开发。`sealed/requestId`模型中的`pattern`目前也不由平台Schema子集执行：固件UUID/定长HEX/AES-GCM拒绝已存在，不能声称HTTP已做正则拒绝。该消费者合同差额保留在DEV-R06：后续可采用平台已支持的长度/字段约束及显式设备端格式验证说明，经新模型修订接入；若选择扩大平台pattern能力须单独冻结，不改已发布模型/迁移，本次不凭该差异宣称绕过动作安全门。

### 仅待验证的有限项

| 原归属 | 复用的软件与必要验证 | 完成条件/停止条件 |
| --- | --- | --- |
| R05-S1-B | 原ID丢业务确认补查代码、平台精确Inbox查询和设备确认掩码已在；缺实板针对性证据 | 后续同候选受控丢业务确认，证明按原消息ID/版本/类型补查、原来源自动耐久回收，无重复业务；PUBACK、仅宿主PASS不代签。未知仍保留来源 |
| TEST-R02/R04/R06现行矩阵 | 当前防拆人工生命周期及15命令正常/非法/重复/过期/忙/断网/超时；六项旧正例按原候选保留，八命令/关锁/输入缺口先关闭或明确支持边界 | 不重跑输入未变且完成定义允许复用的旧项；对缺真实成功来源/测试卡的项保持未验，不能把本行解释为全部命令软件已经完成 |
| TEST-R05/R06统一候选 | 同候选Boot ABI、布局3恢复、ROM/RAM/栈峰值、掉电/跨重启和有限长稳/升级恢复；构建工具和队列软件不重写 | 原固定工具链/备份及资源满足后验证；软件构建、实物动作、长期稳定分别签收，首败/恢复原件保留。缺盘、未知writer、容量或恢复入口不足即停，不自动烧录 |

### 后续能力与非缺陷边界

- 脱离PC的自主冷启动/长期凭据与资格恢复、独立可信时间/熵引导**未实现**，但现行合同明确PC/J-Link与每次RAM置备；不能把本轮认定为承诺已交付自主模式，也不把RAM等待直接当程序卡死。选择自主交付后须先完整冻结保护存储、可信时间/熵、空间/布局和故障恢复方案，不逐点补丁。
- 合壳持续状态/自动恢复保持负责人既定后续范围；普通Sta0/Sta2、静默或门磁都不能冒充可靠合壳来源。独立锁舌/离合/卡滞状态也缺真实传感合同，当前命令受理不产生该遥测能力。
- BLE升级/A-B OTA/通用云端诊断扩展不自动进入本轮；既定PC/J-Link路线及有限诊断已可复用，不以“完整”无限新增工具。

四维结论：事实为上述可定位源码/默认消费者和原登记回执，未重读全部旧原件或读取当前实板；推理不把函数存在等同业务完成，也不把保守ACK等同产品故障；缺失为五组真实来源/硬件/故障输入与当前候选实物/目标资格；推荐先补唯一可独立软件缺口R01，协议成立后再接原功能适配，旧PASS与首败按候选保留。本轮仅审核和登记，不实施代码。源码摘要/只读依据及本次文档检查留在核验APFS主控目录本次回执入口，实际路径为`/Volumes/jagonzn-service/jagonzn-service/.private/closeout-coordination/01a137e6-cdaa-7023-8362-4afb316822a4/sdk-development-gap-review-20261022T212714/`。

本轮收尾：只读源码证据包含18份实际源/构建/模型/平台消费者的行号片段与SHA，243份受跟踪SDK工程文件摘要保持，未改SDK代码/模型/工具；既有失败原件及候选事实不重写。文档门禁990份链接、23项语法例及模块/快照、冻结迁移/单仓策略实际exit0，必要空白检查通过；不把文档检查称为SDK软件或实物PASS。本轮仅9份既有Markdown登记和外设审计回执，未提交、推送、部署。

## 最新执行裁决：平台管理权限，固件默认执行（2026-10-22）

负责人明确撤销实验固件功能资格限制：已实现指令不再由PC/RAM位图另行授权，固件不保留业务参数范围、蜂鸣操作或语音编号允许名单；权限及业务规则归平台处理。下文“资格未启用/临时启用后恢复关闭”等均为旧候选历史事实，不能继续作为后继固件的默认策略。协议类型、实际字节宽度/长度、数据完整性、幂等、设备忙/资源不足和真实执行终态属于执行及编码边界，须明确回传，不静默截断数值或伪报成功。

当前工作区已移除上述额外拦截并完成新应用授权烧录；实板已验证旧配置位图为0时仍默认开放全部已实现操作，三项只读查询通过。未修改平台角色或已发布模型，平台套餐/计量和设备认证继续按既有规则处理。详见文末本片审查。


## 当前验收结论与执行优先级（2026-10-21纠正）

**整锁上下行和报警未完成全量验收。防拆按负责人最新裁决采用“拆开通知→同一活动事故持续更新时间→人工ACK／人工清除”的范围，不自动恢复。** 本轮已实施最近报警时间展示及人工清除规则，软件回归通过；后续新实物通知仍须按实际收包核对。合壳自动恢复转为后续扩展，不再作为当前发生通知范围的阻塞；历史记录中的合壳缺证事实保留，不把它改写成已实现。

命令也未全量验收：15条中6条有指定候选/场景的实物正例（查询3项、延时设置、授时、远程开锁），主动关锁已有失败/UNKNOWN，另8条尚未完成实物闭环；6条正例不代表重复/过期/断网/超时等负例全部通过。当前正常资格不允许把所有命令直接发到实板。逐条状态仍以下方命令差异表和本节验收矩阵为准。

| 优先级 | 必须连续推进的切片 | 完成门槛 / 当前状态 |
| --- | --- | --- |
| 当前防拆范围 | R02-MANUAL 单事故持续报警 | 同一ACTIVE事故只更新最近报警时间，人工ACK保持；不自动清除，人工清除后新通知建新代。实现及回归见下节；新实物通知复验尚未新增 |
| 后续扩展 | R02-D1 合壳恢复来源补证 | 对同一外壳开关的拆开、按住、保持、松开做同步UART/状态对照；查锁控协议/源码的状态查询及可用硬件检测输入。当前未找到可靠恢复来源；普通Path0/Sta0、Sta2、心跳中断或不再播报均不能单独当合壳 |
| 后续扩展 | R02-D2 持续状态及自动恢复开发 | 有可靠来源后增加独立持续状态（候选tamperActive，最终key以新版本合同为准）和有效性/消抖/时间顺序处理；保留tamperNotice发生通知语义。规则按持续状态触发/恢复，迁移旧发生告警须单独审查，不改写旧模型/历史、不静默清旧事故。未实现 |
| 后续扩展 | TEST-R02-D 正确防拆闭环实物验收 | 拆开→ACTIVE；按住确认合壳→CLEARED/AUTO_RECOVERY；ACK维度保持；再次松开→新事故ID。还须验证抖动/重复、持续拆开周期语音不滥建事故、离线拆合顺序重放、重启/未知状态不误清警。未完成；任一核心步骤失败则父任务不通过 |
| P0-4 | R04-B1 cancelLockAlarm停响闭环 | 平台下发→UART编码/回包→命令明确终态→实际语音停止；外壳仍开时状态不得变正常；继续观察是否再次播报，再次触发不失效。未实物通过，不能拿ACK或平台清警替代停响 |
| P0-5 | R04-A closeLock主动关锁闭环 | 在可重复开锁状态下发一次主动关锁，区分自动回锁；核实际机械动作及专用完成证据、平台终态，失败保留UNKNOWN/超时且不换新ID盲重试。现有失败尚未修复 |
| P1-1 | R04-B2/C 蜂鸣及语音命令 | setBuzzer允许值/原值恢复、playVoice已知编号逐项实物/终态核对；未知编号不试碰。尚未完成 |
| P1-2 | TEST-R04/R06-CMD 15命令逐条收口 | 按下表补正例及参数非法、资格拒绝、重复ID、过期/忙、断网/超时和恢复；每项记录commandId/候选/物理结果。缺卡/锁控资料项明确阻塞，不能当通过 |
| 当前P0 | R05-S1 自动业务确认、隔离与满载补报 | 软件实现及离线候选已完成：平台提交后确认、丢确认补查、独立隔离/报警溢出区；已授权迁移实板并证明2条来源自动回收；首轮中断后保留记录恢复运行，已完成“满队列报警→恢复→自动入库回收”；异常重启原因及长期稳定性仍待验证。可靠自主校时仍开放，详见文末本片 |
| 后续 | R03电池与R06其他功能 | 当前无电池，先保留来源/标定阻塞；不再将其审计穿插替代防拆恢复和控制命令主线。统一候选完成后按既有要求审查、获对应授权、集中烧录测试 |

### 当前防拆验收范围调整：发生通知、单条活动事故与人工处理

2026-10-21负责人明确裁决：按只有拆开报警通知、没有可靠合壳信号的现状实施。持续通知保持同一条ACTIVE事故，显示最近收到报警的时间；人工ACK保持，不自动清除。人工清除后新的有效通知创建下一代；已处理消息重放不创建新事故。此前R02-D1/D2/TEST-R02-D的合壳持续状态与自动恢复转为后续扩展，不再阻塞本轮发生通知范围验收，也不标记其技术实现已完成。后续控制命令工作包独立接续。

实施将防拆模板及当前实板规则的恢复条件由EQ0改为LT0；模型tamperNotice合法范围为0～1，因此合法0/1均不能自动清警，保留平台人工清除。当前实板规则`01a15852-b129-7bec-a49e-9dcc637eb202`通过公开API按版本更新至2，前后回执存于忽略目录`tamper-manual-lifecycle-01/`，没有清除/确认现有事故或改写模型。

Console告警历史和设备告警列表以lastReceivedAt显示“最近报警时间”，告警历史详情保留首次命中、激活与最近时间；不按通知追加UI行，不隐藏已人工清除的历史事故。五秒轮询保留，同一ACTIVE事故按后台新快照替换显示。时间表示平台实际接收，不凭周期语音或当前时钟自动刷新。实页核对只有一条ACTIVE的LockTamperNotice，另有既有CLEARED历史；最近时间10:13:27没有被当前13点页面刷新伪更新。

验证覆盖ACK后新通知保持事故ID/ACK并更新时间、0值不恢复、门磁无关输入不清警，以及前端刷新同一行和列表/详情时间展示。回执及截图在`tamper-manual-lifecycle-01/`；本片不要求再次按K1、不发锁控命令、不烧录，不提交、不推送。软件回归不能代替后续新防拆通知的实物收包复验。

### 防拆与控制命令的开发、测试登记

| 切片 | 开发交付 | 自动验证 | 现场验收 / 状态 |
| --- | --- | --- | --- |
| DEV-R02-D1 | 拆/合真实来源与方向、未知/过期语义合同；若参考工程无恢复协议则明确需要的锁控源码或硬件通道，不能伪造实现 | 用原始对照帧验证拆/合/未知可区分，不能拿合成样本填实物证据 | 阻塞：现场已确认开关在密码键盘背板；网口参考工程未定义该输入，完整UART对照未取得恢复字段；缺锁控板状态接口/源码及电气通道定义 |
| DEV-R02-D2 | 新模型持续状态、发生事件、版本绑定/旧来源迁移、专用触发与恢复规则、影子/UI状态与有效时间 | 同一事故重复输入幂等，乱序不倒拨，未知不恢复；确认与条件状态正交；不把旧tamperNotice=1重解释为当前状态 | 未开发；需要D1确定来源，源码缺失时登记阻塞并推进可独立软件合同 |
| TEST-R02-D | 固件→MQTT→原始历史/影子→告警状态机完整链路 | 模型权限/版本边界、重复/离线重放、自动恢复不丢ACK、再次发生新ID | 未执行完整链路；按住合壳自动清警未通过前，R02父项保持未完成 |
| DEV/TEST-R04-B1 | cancelLockAlarm输入、发送/回包关联、明确成功或失败/未知；“停止声音”与“故障恢复”分开 | 合法/非法/未资格、重复/超时等边界；有独立停响完成合同才允许SUCCEEDED | 单次实板收到控制器ACK，但后台TIMED_OUT；后续周期播报及K1再次报警已确认，正在播报时中断效果未覆盖；不清除防拆事故 |
| DEV/TEST-R04-A | closeLock发送和专用完成合同、机械状态与返回一致 | 无专用完成证据不报成功；超时/重复不能重复机械执行；恢复正常参数 | 已有失败，主动关锁仍未通过；须修复后复验 |
| DEV/TEST-R04-B2/C | setBuzzer操作集、playVoice有效编号和结果关联；恢复原设置 | 参数、资格、幂等/超时和恢复边界 | 编码存在，实际声音与命令终态未验 |

### 15条下行命令验收矩阵（当前口径）

以下是实际测试状态校准，不抹去原候选的失败，也不把本轮计划登记当作执行记录。

| 命令 | 已有证据 | 当前尚需开发/测试 | 全项验收 |
| --- | --- | --- | --- |
| readDoorState | 已测门磁双态正例 | 当前候选复核及未知/过期源负例 | 未完成全项 |
| readFirmwareVersion | 已测网口/控制器版本正例 | 当前候选及心跳过期/缺失负例 | 未完成全项 |
| readRelockDelay | 已测专用回复正例 | 断连/超时与重复请求边界 | 未完成全项 |
| setRelockDelay | 已测5→6→5并读回/恢复、同ID | 其余非法/忙/超时边界及当前候选复核 | 未完成全项 |
| setLockTime | 已测成功并核心跳UTC | 锁控重启后恢复、异常时间及长期可靠性 | 未完成全项 |
| openLock | 指定实验资格有语音/机械/平台/记录正例 | 当前候选明确资格、重复/过期/忙/断网/未知终态 | 未完成全项 |
| closeLock | 2026-10-22密码开锁后快速独立关锁、最终锁住的人工正例；平台仍UNKNOWN错误 | 专用完成回包与平台成功关联，缺同步机械/串口边沿证据 | **物理正例通过，平台终态未闭环** |
| cancelLockAlarm | 仅编码/软件侧验证 | 真实停响、复响、再触发、命令终态；不误清故障 | **实物未验** |
| setBuzzer | 仅编码/软件侧验证 | 允许操作、实际声音及原值恢复 | **实物未验** |
| playVoice | 2026-10-22编号11实板按键声通过，平台仍TIMED_OUT | 编号合同扩展及命令完成关联 | **部分通过，命令闭环未完成** |
| registerPasswordUser | 仅编码/宿主验证 | 专用测试用户登记、时段/权限和实际开锁；不动原用户 | **实物未验** |
| removePasswordUser | 仅编码/宿主验证 | 仅撤销专用测试用户，实际密码拒绝及平台终态 | **实物未验** |
| registerCardUser | 仅编码/宿主验证 | 测试卡登记、权限/时段及实际刷卡；当前缺卡 | **缺卡，未验** |
| removeCardUser | 仅编码/宿主验证 | 测试卡撤销后实际拒绝；当前缺卡 | **缺卡，未验** |
| restoreFactory | 仅编码 | 先确认清除范围/恢复备份及相应执行授权，再测实际恢复；不以普通ACK通过 | **未执行** |

报警正确闭环及每条控制命令均需“开发/软件验证/本机平台/当前候选实物/恢复结果”分别记账。只有协议可解析、平台有模型key、HTTP受理、MQTT PUBACK或通用UART ACK，均不能给功能打PASS。提交和推送继续禁止。

## 范围与比较原则

2026-10-16，负责人报告外壳本身处于拆开状态，实体锁每隔几分钟播报“锁壳已拆开”，后台告警列表没有相应信息，并要求对照“新板13上下行全量测试计划”和[原工程功能与上下行清单](JG_M01.md#原工程功能与上下行清单)重新盘点。此次复核将**原工程有名称/结构、当前代码已编码、当前配置可用、实物闭环已验**分别登记。原计划6属性/4事件/15命令不包含防拆、电池、供电或完整运行诊断，不能继续作为整锁能力已全面覆盖的依据；历史通过项保留原候选与场景，不扩大认领。

## 复核环境与现场证据

实物Flash核实为Boot11/应用19。300.042秒观察期间CPU运行、启动计数1不变，但`phase=1`、资格0、网络诊断全0，停留在等待RAM配置阶段；控制器UTC仍为2023年默认日期。本机API8080/8081无监听，正常API读取连接拒绝，Docker依赖容器健康。随后通过仅查询事务，按本测试设备/项目/租户限定查数据库：设备为OFFLINE；影子仍保留旧`online=true,doorOpen=false,unlockCount=10,bleConnected=false,abnormalOpenNotice=1`，不能把旧影子解释成当前在线或当前告警。绑定模型1.0.0摘要`05e55a9845cfd4e348bbb823ee2f77c8bca1330af301da38aec12ed8093f9ea5`，6/4/15的key与当前模型文件逐项一致。该设备仅查到一条异常开门测试规则且已禁用，历史2条实例均CLEARED/ACKNOWLEDGED；事件历史有异常开门5、门磁10、开锁记录7，没有防拆事件/属性/规则。这是直接数据库诊断，不能替代当前HTTP或Console验收。

## UART新增观察与判定边界

只读旁观现有接收环，不消费字节、不写RAM/Flash、不复位、不派发命令。离线重核已保存的五分钟回执：采集窗口为北京时间15:53:00.020～15:57:58.865，共299帧且帧校验均通过；其中297帧为方向1/命令01/22字节心跳，另2帧为方向1/命令0C/1字节。心跳中295帧`Path0/Sta0`，北京时间15:53:55.488观察到`Path7/Sta1`，随后15:53:56.481观察到`Path7/Sta2`；15:55:13.444与15:55:13.929收到两帧0C。采集器记录采样3440次、观察8629字节、149次头指针不稳定快照被跳过且未报告potential gap；该统计不等于获得了逐字节原始抓取。控制器时间仍在北京时间2023-12-27 19:00:02～19:05:01，与2026主机采集窗口不一致；前后整片Flash摘要一致。现有UART解析器（`jagonzn-device-sdk/at32/src/jagonzn_lock_uart.c`）拒绝`Sta>1`；运行层只转换Path1～4/6/7，Path5不生成蓝牙开锁，Path7另要求门磁开启。未知命令被跳过，缺少可上报的未映射状态诊断。故当前确实存在实板状态超出现有解析合同的情况，但不能将`Sta2`或`0C`自行定义为防拆：原工程只解释Sta0/1，0C在旧代码中是恢复网络参数请求，不能为试验直接执行它。本次复核仅基于已有摘要回执；其中没有与拆壳语音同步的时间证据，不能判定字段语义。

第二段采集尝试后，负责人回复“刚播报拆壳”，接收回报记录时间为北京时间16:00:37.691；音频起点/回复延迟未测量。第二段Commander采集中断，回执为completed=false，原收集器未在异常时保存未满60秒的部分帧，因此本次人工回报没有可配对的完整帧证据；保留失败，不把第一段较早的Sta2强行配对。收集器已补异常时保存部分观测的逻辑，未因此再次连接实物。外壳已拆开是人工确认的物理事实，语音确实发生；“具体哪个UART字段表示防拆”仍未核定。当前停在phase1，即使语义明确也未进入业务发布；默认控制器日期亦不能改用PC接收时间伪装成真实发生时间。

证据在忽略目录`.private/at32-validation/replacement-board-platform-13-02/application19-capability-audit-01/`的`uart-receipt.json`、`platform-receipt.json`、`database-receipt.json`、`model-comparison.json`，以及`application19-capability-audit-followup-01/{uart-receipt,human-voice}.json`。数据库采集已保存完整受限结果，首次控制台摘要把物模型字典当列表导致输出错误，随后离线解析证明6/4/15集合一致；未改数据库、未重新发布模型或启用规则。主应用及原控制器程序均未烧录。

### 外壳检测开关对照

2026-10-19，负责人确认正常新板温度正常、12V稳定、J-Link/SWD及锁控排线连接且命令空闲，外壳拆开，并指出实际检测开关“按住表示合上，松开弹起即播报锁壳已拆开”。本轮以已安装Boot11/应用19为对象，仅旁观接收环；用户按住、释放同一开关两轮，均确认释放后听到拆壳语音。两轮分别完成180.235秒和180.212秒采集：第一轮179帧心跳（177帧Path0/Sta0、各1帧Path8/Sta1和Path8/Sta2）；第二轮178帧心跳（176帧Path0/Sta0、各1帧Path8/Sta1和Path8/Sta2）及两帧0C。两轮Path8的Sta1→Sta2都落在已确认按住之后、释放/语音反馈的操作窗口内，支持**本板Path8与拆壳发生信号关联**；此前Path7推测不作为防拆映射，Sta2也不另算第二次事故。音频起点、开关电气边沿及人类回复延迟未测，回执仅保留解析摘要，不能扩展为跨板型完整协议。

负责人最后确认再次按住20秒期间没有拆壳语音，但恢复按压请求距第二轮采集结束仅约7.4秒，完整20秒按住窗口没有被采集覆盖。当前没有持续状态位或独立恢复报告的合格证据，不能据此实现tamperActive、把普通Path0心跳视为恢复、或自动清平台告警。第二轮的两帧0C出现在按压操作附近；第一轮无0C，仍只保留未知来源，不定义为恢复码，也没有响应执行。

随后补做长按恢复观察：用户确认按住后至收到松开指令的窗口为81.232秒，其中保存80个普通Path0/Sta0心跳，没有Path8或独立恢复帧；松开并确认拆壳语音的窗口再次保存Path8/Sta1→Sta2。用户再按住并最终确认期间无拆壳语音，但第二段在“已按住”反馈后的可直接配对采集仅12.710秒，整轮因通信/清理失败不能判通过。最后成功落盘的320.205秒回执保留319帧：315个普通心跳、两个Path8心跳及两帧0C；没有末尾CPU状态或整片Flash复核。此次只证明第一段较长按住窗口未见独立恢复码，不能证明协议永远没有恢复报告；持续状态与自动解除仍不具备实现依据。

该失败暴露宿主工具的明确缺陷：关闭Commander的stdin管道抛出`OSError(22)`，遮住原始操作异常并阻止采集器finally中的最后保存。已修正宿主探针清理（`jagonzn-device-sdk/at32/tools/native_probe.py`）：逐条清理已退出进程的管道，记录安全错误类别；进程退出未确认时停止后续操作，已有操作错误保持原异常。新增清理失败回归（`jagonzn-device-sdk/at32/tests/test_native_probe_cleanup.py`）6项通过，全部AT32 Python测试122项通过。采集脚本另补嵌套finally，清理失败也保存部分回执；该修复后的实物复验见下段。AST比对确认仅修改close与增加sys导入，连接构造、读写/复位操作及原电压策略均不变；保留旧批准文件和源码原件，以新的只改清理来源回执重新绑定本机实验入口，没有放宽准入条件。

本轮恢复观察的证据为忽略目录`application19-capability-audit-20261019-restore-01/`中的`uart-receipt.json`、人工时间回执、`host-failure.json`、`summary.json`、`at32-unit-tests.log`和`native_probe.before.py`；安全保存的新采集入口为同级`audit-uplink19-safe-close-20261019.py`，清理来源绑定为`probe-close-source-rebinding-20261019.json`。该失败会话起始millis为273392，小于前轮结束429417，跨会话连续性再次不成立；没有新的实物复位原因读回，仍不认定重启根因。该段收口时没有重新连接目标、置备或执行任何锁控命令，后续复验单独登记。

修复后复验：`application19-capability-audit-20261019-restore-02/`在建连阶段失败，没有开始采集；新脚本正常保存原RuntimeError回执，未再次由管道清理异常遮盖。负责人随后回复“已恢复，重新读取”，具体恢复动作未说明；按此指令新建`application19-capability-audit-20261019-restore-03/`，完整完成180.157秒只读采集和正常退出，178帧均为Path0/Sta0心跳。负责人确认从回复“已按住”起始终按住、期间没有拆壳语音；该确认后的有效采集覆盖116.356秒/116帧，完整长按窗口已取得，仍未见独立恢复报告。该结果通过的是本板“长按无语音/采样仅普通心跳”和新工具正常采集退出，不代表独立恢复协议或自动清除告警通过。

本次成功复验millis由65385增长到247512，CPU前后运行、phase1/error0/资格0；28次不稳定快照被跳过，未报告potential gap。整片Flash前后摘要仍为`f98c96707954311d4a48a8e76c9ffb79ab41aff043b8ae57b3b4a9e419f504a0`，9条来源及其中3条不可转换来源保持，`probeCloseErrors=[]`。没有Flash/RAM写入、软件复位、来源确认或平台命令；异常断连和此前跨会话运行计时回退的原因仍未关闭。输入摘要、人工窗口及范围断言汇总见该目录`summary.json`；此前全部失败证据保留。本轮仅更新现场证据和计划，使用`--skip-maven`复验文档静态门禁；沿用同HEAD且源码未变的上一轮122项宿主及完整Maven文档门禁回执，不重跑固件或后端测试。

两轮成功采集均CPU运行、millis增长、phase1/error0/资格0，整片Flash前后及跨轮摘要均为`f98c96707954311d4a48a8e76c9ffb79ab41aff043b8ae57b3b4a9e419f504a0`；9条业务来源（其中3条不可转换）保持，不确认/删除。首次50ms轮询采集在170.188秒时Commander失败，已保存169帧部分回执；随后新会话millis由429143回落至44376，负责人确认期间未拔插电源/J-Link、未复位、未见灯全灭，重启/运行连续性中断原因未定。改为200ms轮询并每10秒落盘的两轮通过，不据此宣布异常重启已修复。没有Flash/RAM写入、软件复位、锁控命令或服务启动。

证据位于忽略目录`.private/at32-validation/replacement-board-platform-13-02/`的`application19-capability-audit-20261019-01/`（失败及部分帧）、`application19-capability-audit-20261019-switch-01/`、`application19-capability-audit-20261019-switch-02/`（成功采集及人工时间回执）；绑定输入摘要和两轮断言的汇总为`application19-capability-audit-20261019-summary-01/summary.json`。R02现在可按“发生通知”路线设计软件：Path8/Sta1作为候选发生来源，Sta2不重复建事故；仍须验证重复播报/去重、时间无效隔离、耐久重放、新模型版本及平台规则，不能认领已经上报或告警闭环。

## 上行差异对照

原始协议依据见[板间串口与原始状态](JG_M01.md#板间串口与原始状态)、[当前UDP上下行](JG_M01.md#当前udp上下行)、[保留的旧二进制协议上下行](JG_M01.md#保留的旧二进制协议上下行)；以下维护当前覆盖和缺口。

| 信息 | 原工程/实物依据 | 当前安智云（jagonzn-service）实现与缺口 |
| --- | --- | --- |
| 板间心跳 | UART01，每秒；22字节含开锁次数、UTC、BLE状态、Path/Sta、密码编号、卡号、BLE MAC、版本 | 已收发；心跳不是一条同名云属性，Sta2和未知帧未形成业务诊断；心跳没有电池字段 |
| 平台在线/保活 | MQTT接入及online状态 | 就绪后约30秒上报`online=true`，连接状态另由平台维护；冷启动未置备时无此上报，旧影子不会因离线自动变false |
| 门磁/开关门 | PB3及原记录bit0 | `doorOpen`＋`doorChanged`，已有实物双态/离线补报证据；不代表锁舌状态 |
| 开锁计数 | UART uint32计数 | `unlockCount`，已有真实计数变化；不是收到消息数，也不是完整动作记录的替代 |
| 蓝牙连接及蓝牙开锁 | 心跳BLE位/Path5 | `bleConnected`已编码，真实连接/断开未验；Path5没有进入当前`unlockRecord`方法，不能声称蓝牙开锁已上报 |
| 远程/本地密码开锁 | Path1/3及计数；兼容资格单独登记 | REMOTE、LOCAL_PASSWORD有历史实物闭环；当前冷启动待置备，不继承历史在线状态 |
| 动态密码/卡开锁 | Path2/4、编号/卡号 | 已编码对应事件方法，动态密码/MF卡实物来源与闭环待验 |
| 异常开门/密码试错 | Path7/6，旧类型F/D | 两发生属性＋两事件；异常开门闭环有应用18历史资格；2026-10-22实体5次错误输入后暂时锁定，试错属性/事件/历史/影子/告警及本次来源自动回收通过；专用规则启用。告警确认/人工清除、有效密码证明键盘已恢复、清除后生成新事故已于同日实板验证；精确锁定恢复时长未验；离线试错耐久保存/复位后保留/恢复RAM配置后补报与自动回收通过，但RJ45回插导致复位且无法自主联网，本轮网络恢复验收未通过 |
| 拆壳/防拆/防撬 | 10月19日同一外壳检测开关两轮按住/释放，释放伴语音且同窗均见Path8/Sta1→Sta2 | 当前固件忽略Path8，没有防拆属性、事件或告警规则；可按本板“发生通知”路线设计，Sta2不另建事故。持续状态、恢复码及自动清除缺证；不能用`abnormalOpen`冒充防拆 |
| 电池电压/电量/低电 | 旧PA5 ADC候选、分压及电量转换函数；旧0200 E3固定100/420/600，840D查询固定0，采样函数未接入调用 | 当前不初始化这条ADC采样、不上报电压/百分比/低电；需要先确认测的是哪块板/哪路电池、是否装电池、分压/标定及化学体系，不能沿用固定值或无来源补0 |
| 外接DC/USB/充电状态 | 参考源码有USB/DC检测候选及充电事件空分支，非实物接线证明 | 当前没有供电来源/插拔/充电事件映射；电源检测与充电状态不能互相替代，板级通道待核 |
| 锁舌/离合/卡滞 | 目前仅人工机械观察，未取得独立传感字段合同 | 没有真实`locked`/卡滞属性；`closeLock`ACK或门磁关闭都不能伪造锁舌传感结果 |
| 时间/版本/设备诊断 | 心跳UTC、控制器版本/BLE MAC，网口固件版本；RAM保留启动/网络诊断 | 版本查询可用、UTC用于记录；运行时长、重启原因、内存/栈峰值、队列积压/未识别协议等尚无完整云诊断。BLE MAC/卡号等按身份与敏感数据边界处理，不为“全面”把所有原始字段公开 |

### 心跳字段与MQTT属性快照处理（四字段已完成平台对账）

锁控板每秒发送的有效`55 AA / DRT=1 / cmd=01 / len=22`心跳，负载当前解析为以下字段。字节偏移均相对22字节负载；该帧不含电池电压、电量或供电状态。

| 偏移 | 字段 | 用途及上报边界 |
| --- | --- | --- |
| 0–3 | `unlock_count`，小端uint32 | 最新有效心跳值映射到已有`unlockCount`属性；有开锁来源时仍由独立事件队列上报来源记录，不能按MQTT报文数累加 |
| 4–7 | `utc`，小端uint32 | 作为锁控来源发生时间；只在时间有效时转换事件的`occurredAt`，不作为电池/在线时间或常驻属性 |
| 8 | `ble_status`，0/1 | 映射到已有`bleConnected`属性；只表示蓝牙连接状态，不代表蓝牙开锁成功 |
| 9低4位/高4位 | `Path` / `Sta` | 按已确认来源合同转换开锁、试错、异常开门等事件；未知组合仅记录诊断，不创建业务事件。Path8防拆仅在后续获准候选中处理，应用19仍忽略 |
| 10 | `password_index` | 仅在有效密码来源事件中按模型合同带出，不作为常驻属性 |
| 11–14 | `card`，4字节 | 仅在有效MF卡来源事件中按模型合同带出；普通心跳不公开卡号 |
| 15–20 | `ble_mac`，6字节 | 仅作受限本地诊断，不上报云端 |
| 21 | 控制器版本 | 当前用于`readFirmwareVersion`命令回复；已绑定物模型没有对应常驻属性，因此不塞进属性JSON |

网口板PB3消抖采样提供独立`doorOpen`状态，不从UART心跳推导锁舌是否锁定。烧录前应用19的在线属性报文只有`online`；本次源码调整周期属性生成器，在连接后的首条属性报文及之后每30秒把当前已知的`doorOpen`、`unlockCount`、`bleConnected`与`online`一并发布。心跳每秒更新内存快照，不逐秒制造MQTT报文；门磁变化及开锁/告警来源仍使用原有QoS1事件队列。没有可信采样的字段省略，不伪造0值。当前平台模型1.0.0包含上述四个属性键，本切片不更改物模型；电池/低电、供电及完整防拆告警闭环仍按独立差异验收。

2026-10-19，保留全部当前上报、TLS/证书检查、QoS1与持久来源后，ARM链接超限已解决。MQTT状态快照复用现有发布封装，版本号校验按每段最多5位且不超过65535进行等价有界校验；Keil ARMCC 5.06u6/build750使用原七单元紧凑配方、跨模块优化和显式共享ABI宏，并以`--bss_threshold=0`将零初始化标量放入标准启动清零的BSS，避免Flash存储零副本。未扩大64KB应用分区或更换Boot11。通过候选位于`.private/at32-validation/mqtt-heartbeat-uplink-20261019-21/`：应用65,360/65,536字节（余176），静态RAM32,176/32,768字节（含8KB栈，未认领运行峰值通过）；AXF/HEX/BIN逐字节一致。独立目录`-22/`重建的BIN摘要一致。应用SHA256为`a6c698055c0a6bf576122d6c44d9420f7c46fd161efed18c8ac4b05f914c0fb8`。此前失败尝试保留原回执，不覆盖失败结论。

`.private/at32-validation/mqtt-uplink-snapshot-20261019-14/host-receipt.json`完整宿主回归通过：TLS、周期四字段快照、QoS1重发/确认/重连、命令、门磁、UART、持久来源、单来源缓存等价和跨库加密用户封装。MQTT边界另覆盖uint32最大值、最大合法版本、超长/越界/前导零版本拒绝、未知字段省略、无版本及不足容量；周期场景另模拟跨30秒更新门态/计数/BLE，并收到两次PUBACK；构建资源守卫8项通过。实际包C Boot/解压检查通过70组有效向量、100组畸形输入、2817处恢复截断。文档门禁退出0（935份链接、Java一致性及后端BUILD SUCCESS），`git diff --check`通过。上述是合成宿主证据，未替代实物MQTT接收、属性历史或影子验证。

离线候选包与统一审查材料放`.private/at32-validation/mqtt-heartbeat-uplink-20261019-review/`，包内Boot11为8,160/8,192字节，应用缓存49,562/51,200字节。包SHA256为`9280fd3c3cca6e396bfc06c170cfa473a2eef3c8f9a8261e0c05d6693ae37e42`；组包使用已留存的一致历史备份作离线差异比较，不冒充当前新鲜设备备份，也不产生执行脚本。后续先取得该候选对应烧录授权，写前重新核对目标、温度/空闲状态、新鲜双备份及Boot11/业务四页保留计划；通过后再写应用/缓存/元数据，并校验整片。烧录后逐一对账原始MQTT属性收包、平台属性历史和影子四键及时间，再验证事件/告警。该离线审查阶段尚未烧录或复位，板上仍为应用19；其后的授权执行和平台结果见下段，未提交、未推送。

负责人随后已批准上述应用及离线包摘要的烧录/受控验证，并确认温度、供电、空闲。执行预检中Windows USB和Commander枚举均识别同一探针4025066983，但建立探针会话持续超时，未获得目标电压/Flash回执；平台API可用，设备OFFLINE且无进行中命令。新鲜双备份尚未取得，未生成当前目标写入计划，未烧录、未复位。已请求仅重新连接J-Link USB后复验，原候选授权保持有效；证据在`.private/at32-validation/mqtt-heartbeat-uplink-20261019-execution/authorization-and-blocker.json`。

### 2026-10-20 候选烧录与平台四字段闭环

负责人重接J-Link USB后，新鲜整片双备份一致，摘要`f98c96707954311d4a48a8e76c9ffb79ab41aff043b8ae57b3b4a9e419f504a0`；确认原Boot11/应用19，CPU运行、phase1/资格0。按已批准应用摘要`a6c698055c0a6bf576122d6c44d9420f7c46fd161efed18c8ac4b05f914c0fb8`及包摘要执行，仅从0x08002000写118,784字节，Boot11与末尾4KB业务页逐字节保留（备份清单含9条来源）。写后整片摘要`045f9fa32fd2ca013fa753fc9c255753054923ec330c8de49de4dc438efd14b2`与派生计划完全一致；受控启动、RAM置备、新鲜UTC/熵及默认资格2060通过。未自动开锁或发送其他平台命令。J-Link报告3.77V，沿用负责人此前明确接受的本板试验范围；不改变标准探针电压检查策略，不据此认领硬件电气合格。

真实Broker仅为本设备属性主题建立临时trace，先观察到历史来源补报，之后连续取得7条四字段快照，`online=true, doorOpen=false, unlockCount=10, bleConnected=false`。Broker接收时间为UTC 2026-10-20 00:33:49.773～00:36:55.498（北京时间08:33:49～08:36:55），相邻间隔30.934～30.979秒；本轮没有操作门磁或密码，验证的是当前稳定值而非变化触发。平台消息列表找到全部7个messageId；每条四键按相同`occurredAt`、数值、模型1.0.0和quality=0匹配，共28个属性历史点；reported影子四键一致，设备ONLINE。额外`abnormalOpenNotice=1`为既有影子状态，本轮不认领其新发生或解除。最终只读复核CPU运行、phase4、error0、启动计数1，MQTT确认计数83，UART未报告解析错误；这不是长期稳定性、运行栈峰值或全告警验收。

首轮日志读取时只看到历史补报，曾过早推断周期快照被饿死；完整trace证明该判断不成立。保留初始失败推断文件，并用`platform-verification.json`明确取代其结论；基于误判做的调度试改已逐项撤回，源码及宿主输入摘要重新与获批构建/回归回执一致。该试改的离线包标为NOT_SELECTED且未烧录，没有追加未经授权的固件写入。临时trace已删除，探针会话已关闭。

证据统一在`.private/at32-validation/mqtt-heartbeat-uplink-20261020-execution-01/`：`preflight.json`、`firmware-plan/pc-upgrade-plan.json`、`execution-authorization.json`、`execution-receipt.json`、`startup-receipt.json`、`mqtt-final-trace.json`、`platform-verification.json`。本切片完成设备MQTT接收→属性历史→影子四键对账；电池/低电、供电、完整防拆报警和其他下行/人工动作仍按本文件差异任务独立推进，不能扩大为全部上下行已验收。全程不提交、不推送。

### 2026-10-20 自动查询、参数及来源证明复验

沿用已批准并烧录的`a6c698...`完整候选，未另烧固件、未复位、未修改实验资格。正常平台API三项查询均SUCCEEDED：门磁false、网口`2.2.0-dev`/控制器14、回锁延时5秒；各查询相同Idempotency-Key再次提交返回同一commandId，仅创建3条命令。随后读5→设置6→读6→设置5→读5全部成功，参数已恢复；`setLockTime`成功后读心跳UTC与主机差约0.622秒（单次观察，不是长期精度验收）。合计9条正向命令成功。保持资格2060时发送`cancelLockAlarm`得到FAILED/`PROTOCOL_UNQUALIFIED`，是资格拒绝负例通过，不是实际停响通过。没有发送开锁、关锁、播放语音或用户权限写入；开锁计数10和启动计数1未变化。

当前项目PROFESSIONAL/ACTIVE，上行条数/字节/时序点日额度均NORMAL；仅1条已停用的异常开门规则、2条既有CLEARED/ACKNOWLEDGED事故。尚无已启用防拆/低电规则，不能把历史列表为空算新报警通过。本次没有启用规则或清除/确认告警。四键最新历史和reported影子继续可读。

**队列与历史债务。** 只读导出9条持久来源：3条当前转换失败，6条可转换。使用精确messageId、原时间/正文、模型和完整属性秒窗口/事件详情证明，其中3条取得完整平台业务证明；另外3条在2026-10-15 11:43:45Z、11:43:46Z、11:55:42Z有已处理属性日志，但对应历史API空。限定项目/设备/时间窗的数据库READ ONLY事务进一步核实原始点为空，不是只看旧影子或PUBACK。当前12个月历史额度正常；旧[应用14记录](JG_M01.md)登记FREE已用935/700且DEGRADED，降级时保留消息日志/影子而跳过历史。专业版激活于同日12:38:37Z之后，`PropertyIngestionService`的已有messageId幂等路径不写历史，因此重复补报不能修复这3条。属于历史降级缺口，不认定当前固件丢字段或当前专业版历史入库失败。

本轮未确认/释放/删除任何来源，队列仍9/9；上述3条完整证明仅是后续受控对账输入，另6条保持隔离/待处理。新事件的队列背压与旧来源迁移仍未收口，不能据周期属性已通过宣称告警链路全面稳定。后续按“有完整证明的来源逐项受控确认、降级缺历史保留独立修复/裁决、不可转换来源补协议/原始时间证据”处理，不用改原messageId、发生时间或清空队列掩盖问题。

证据在`.private/at32-validation/mqtt-uplink-query-20261020-01/`：`receipt.json`、`parameter-time-receipt.json`、`clock-and-guard-receipt.json`、`outbox-current.json`、`source-proof-receipt.json`、`missing-history-detail.json`、`database-history-audit.json`、`quota.json`、`summary.json`。旧降级依据为`replacement-board-platform-13-02/application14-remote-open-01/property-proof-diagnostic.json`，专业版激活回执原件保留。未修改数据库、未固件重烧、未提交推送。

### 2026-10-20 遗留来源与队列满阻塞处理

负责人要求“处理遗留阻塞”后，本轮按来源逐项处理，不清空队列、不调整额度、不重烧固件。确认前对当前整片做新鲜一致双备份，绑定已安装应用摘要`a6c698...`、原Boot11、正常平台身份及当前C来源转换器；只在补报批次空闲时，通过原确认邮箱携带新鲜generation、递增序号和精确sourceRecordId操作。已取得完整业务证明的3条旧来源成功耐久确认。释放空间时固件将此前队满无法落盘的授时后门态快照写入，产生2条新来源；两条均在正常API精确消息日志/属性历史证明后确认。首次工具因假定固定数量减一而停止，后续因并发新增来源导致generation变化再次停止；两次均未重发已成功确认，读取实际ID/原文后接续，失败检查及各阶段原件保留。

**降级历史修复。** 其余3条可转换旧来源不是按日志直接放行。先逐一核对PostgreSQL inbox的冻结模型ID及PG_JSONB_TEXT_V1_SHA256正文摘要、精确已处理消息日志、板上来源原文和当前12个月历史权益，三者一致。按原messageId/occurredAt/属性值及原冻结模型1.0.0，准备7个缺失原始点（1＋3＋3）的一次事务补录，先ROLLBACK演练验证7点/3消息/1审计，再正式提交。审计action=`DEVICE_LEGACY_PROPERTY_HISTORY_RESTORED`，auditId=`01a156e9-5823-719f-8fc7-305418ecaa6f`；明确是维护补录，未修改原inbox、消息日志、降级判定、原发生时间、当前影子或额度，不冒充当时已保存历史。按标准函数检查聚合回补窗口，因在滚动7日内返回无需额外回补任务，不据此认领聚合刷新已完成。重复执行补录脚本被既有原始点检查拒绝并回滚，未产生第二份历史或审计。随后重新走正常API完成3条来源的完整业务证明，才逐条耐久确认。

**实际收口。** 原9条来源中6条完成完整证明并释放，另2条本轮新来源亦入库/证明/确认，共8次不同来源确认。当前队列3/9、空余6；35秒被动复验generation179和数量3保持不变，CPU运行、phase4/error0、启动计数1、开锁计数10，MQTT确认733→734；设备ONLINE、四键历史及reported影子继续正常。整片前后比较仅0x0801F000～0x0801F7FF两个来源页改变；Boot/应用/缓存/元数据及命令日志均不变，未重烧、未复位、未发送机械命令。

剩余3条的原始UTC均在2023年，分别为1703675705、1703682819、1703673876；没有可信的真实发生时间。仍留在设备隔离、逐条96字节与处理前原件相同，并另存受限PC备份/摘要，不改成当前时间、不按已上报成功确认。它们不再导致队列满，但旧模型到新防拆模型的非空来源迁移仍需独立方案，不能把本轮结果写成全部来源清零或新模型迁移完成。

证据在`.private/at32-validation/legacy-source-resolution-20261020-01/`：新鲜双备份、阶段来源页/清单、各确认回执、`history-restoration-plan.json`、演练/正式SQL与日志、`history-restoration-receipt.json`、`restored-business-proofs.json`、`duplicate-restoration-guard.json`、`quarantined-sources.json`、`quarantine-byte-identity.json`、`final-verification.json`及`resolution-summary.json`。中途6来源整片副本由处理前未变区及准确的该阶段2KB来源页重建，`snapshot-provenance.json`明示重建身份；不冒充原始整片读回。备份目录受Git忽略并限制本机访问。本轮未提交、未推送。

## 下行命令差异对照

以下“通过”仅指既有指定候选/场景；前述审计时phase1没有平台命令链路，2026-10-20四字段候选已联网并恢复默认资格2060，本轮未派发下行命令。上轮结束的正常资格2060仅含回锁查询、回锁设置、授时，另加两个本地查询；开锁/关锁等均曾按独立实验组临时放行，不能把模型有命令等同于当前可执行。

| 命令 | 编码/通道 | 实物及闭环状态 |
| --- | --- | --- |
| `readDoorState` | 消抖门磁查询 | 正例及双态读回通过，未知/过期真实来源完整负例未齐 |
| `readFirmwareVersion` | 网口版本＋3秒内控制器心跳版本 | 正例通过，不是USB/J-Link枚举型号查询 |
| `readRelockDelay` | UART09查询 | 专用回复读回通过 |
| `openLock` | UART02，01/01 | 历史实验组有机械动作、命令成功、计数及唯一REMOTE闭环；同ID/过期/忙等全部动作负例未齐，正常2060不含OPEN |
| `closeLock` | UART02，01/00 | 18/19均缺关锁回执而超时/UNKNOWN；主动关锁未通过，不能借自动回锁判成功 |
| `setRelockDelay` | UART09设置后查询 | 5→6→5及读回、同ID不重做通过 |
| `setLockTime` | UART03 | 授时/新心跳核对通过；冷断电后的默认日期和长期精度仍开放 |
| `cancelLockAlarm` | UART0A，02 | 有编码；收到专用回包/通用ACK仅结束接收，尚无可靠停响终态；当前资格未启用，真实停止拆壳语音及是否再次触发未验 |
| `setBuzzer` | UART04 | 已编码，操作允许集合及实际响应/恢复未验；不能当作防拆解除 |
| `playVoice` | UART07 | 已编码，仅旧按键声0B有来源，完整语音编号表/实物播放未验 |
| `registerPasswordUser` | UART11、密文专用输入 | 已编码/宿主验证，实物测试用户登记/时段生效与闭环未验 |
| `registerCardUser` | UART11、密文专用输入 | 同上，缺当前可用测试卡，实物未验 |
| `removePasswordUser` | UART12、类型1 | 已编码，撤销后实际拒绝与闭环未验，不删除原用户试碰 |
| `removeCardUser` | UART12、类型2 | 已编码，板端支持及撤销后实际拒绝未验 |
| `restoreFactory` | UART08、01 | 已编码，清除范围/权限恢复合同未齐，未执行；普通ACK不算恢复出厂成功 |

声音停响、物理告警条件恢复、平台ACK、平台告警清除是四个不同事实。即使后续`cancelLockAlarm`能停响，外壳仍拆开时会否再次报警仍需实测，不自动清平台实例。旧UART05/06原始权限块、0B/0C网络设置/恢复及旧UDP明文配置不是额外已交付平台命令；维护采用既定PC/J-Link网络板路线，锁控/BLE升级继续因资料缺失暂缓，不重新启用旧明文入口或伪装支持A/B OTA。

## 工作包总览

工作包与[原T00～T11测试计划](JG_M01.md#新板13上下行全量测试计划)关联；开发任务和测试任务分别见下文，不能以候选数量认定完成。

| 工作包 | 开发/补证内容 | 验收标准与当前状态 |
| --- | --- | --- |
| R01 未映射锁控协议 | 保留未知帧/Sta的安全诊断，核定Sta2、Path7/8与拆壳的关系，核对0C真实来源；缺锁控源码时使用同步被动证据，不执行未知控制 | 释放/语音与Path8/Sta1→Sta2关联保留；修复后完整180秒采集通过，其中116.356秒确认按住窗口仅普通心跳且人工无语音。没有取得独立恢复字段，持续状态、Sta2完整合同及0C含义仍开放 |
| R02 防拆上行及告警 | 持续拆壳状态、合壳恢复来源、发生事件、模型及专用触发/恢复规则 | **父项未完成**；发生通知上平台、人工ACK/清除及离线重放子项已有证据；按住合壳自动清除未实现/未验证，不能算正确报警闭环。优先执行R02-D1/D2与TEST-R02-D |
| R03 电池与供电 | 确认采样板/引脚与是否存在电池，校核ADC分压/比例/滤波、供电来源；取得曲线后再加百分比/低电 | 2026-10-21已完成R03-A1来源/平台核对及旧算法4096点复算；采样网络/标定与电池参数未确认，驱动、百分比及低电闭环仍未完成 |
| R04 控制命令完成合同 | cancelLockAlarm停响、closeLock主动关锁、setBuzzer/playVoice及15条命令逐项验收 | **父项未完成**；主动关锁现有失败未关闭，停响/蜂鸣/语音未实物验；查询/参数/授时及历史OPEN仅有各自正例。按顶部矩阵逐项收口，不以ACK代替执行完成 |
| R05 冷启动及运行可观测性 | 本机后台/接入服务前置检查、既定PC辅助RAM恢复、控制器可信时间、队列积压/未知状态诊断 | 2026-10-20当前候选已联网，API与既定PC恢复/UTC/熵置备、三查询和参数/授时复验通过；异常重启根因与真正冷断电自主恢复仍未验 |
| R06 完整实物收口 | 原T02/T06的蓝牙/动态密码/卡及用户时段、T08动作负例、T09资源长稳、T10/T11维护剩余项 | 硬件来源、软件编码、模型绑定、平台入库和人工动作逐项配套；当前四字段候选ROM余176字节、静态RAM余592字节，栈峰值和剩余功能仍待验 |

本轮为范围复核、被动观察和文档更新，没有派发开锁/关锁/取消报警、恢复出厂、启用规则、确认/删除业务来源或升级锁控/BLE；没有提交或推送。不能宣称已经修复防拆上报、电量或冷启动接入。


## 开发任务

开发任务按差异登记，状态与测试任务分开维护。以下父工作包尚未完成，各切片按证据分别登记；已存在的编码、旧回执和被动观察仅作为输入，不自动关闭任务。

| 任务ID / 对应工作包 | 开发内容 | 交付物 / 完成条件 | 当前状态 |
| --- | --- | --- | --- |
| DEV-R01 / 协议识别 | 增加有界的未知命令/未知Sta诊断；保留帧方向、命令、长度、校验、采样时间及原始状态；核对Sta2、Path7/8、0C与实物状态的关系。区分传输层可解析与业务含义已确认，未知命令不能触发执行 | 已核定的协议映射、来源/触发/解除说明、解析及边界测试；诊断不泄露密码/卡号，不把未知状态当开锁成功 | PC侧离线分析器和既有摘要复核已完成；10月19日两轮确认Path8释放/拆壳语音关联。固件侧有界诊断集成、Sta2与0C完整语义和独立恢复仍待完成 |
| DEV-R02 / 防拆上行与平台告警 | ~~发生通知、持久上行、模型/规则及单事故人工ACK/CLEAR、Console接线~~按R02-MANUAL已完成 | 沿现行人工处理范围验收；旧模型/事故不改，离线重放及同事故更新时间可解释 | 不再列当前代码待办；合壳D1/D2/TEST-R02-D为后续扩展，不因未自动恢复否定已接发生通知；当前候选实物负例/长期资格另验 |
| DEV-R03 / 电池与供电 | 核实采样板/通道、分压、是否装电池及供电来源；实现标定后电压采样/滤波/有效性。仅在电池体系与曲线确认后实现百分比/低电，充电状态需独立来源 | 实测电压/供电模型及上报周期；缺来源、无电池或未标定不伪造百分比；替代旧固定值，形成低电规则方案 | R03-A1来源审计完成：旧固定报文、整数比例/单位、uint8截断及未接调用缺口已复现；当前模型/影子无电池字段。A2及后续仍依赖板级接线、标定和电池参数 |
| DEV-R04 / 控制命令结果 | 定位主动关锁发送/接收合同；核定取消报警、蜂鸣器操作及语音编号。补正确结果关联、超时/未知屏障和参数恢复，分别记录停响、条件恢复、平台确认与清除 | 对应C03/C06/C07/C08各自的已核定输入/终态与实现；不以通用ACK或自动回锁代替机械完成 | 只读复核旧参考工程确认平台0x8500关锁分支会走`PATH_NET/LOCK_OFF`，生成UART命令0x02、参数`[1,0]`；旧`Send_command_now`的RT_OK来自ACK标记，不含独立锁舌位置证据。该静态来源缩小了发送编码差异范围，但不证明新板当前控制器合同或机械结果；当前实物CLOSE仍未获应答 |
| DEV-R05 / 冷启动与运行诊断 | 补本机服务/接入前置检查、既定PC辅助RAM恢复与可信授时流程；提供配置待恢复、连接、时钟、队列、未知协议等必要诊断；避免旧online影子造成在线误判 | 冷启动和异常恢复路径、正常查询及诊断输出；保留未确认来源/命令屏障，不以删除队列或改写发生时间恢复表面在线 | Commander清理修复6项聚焦/122项全量工具回归通过；修复后原始建连失败正常落盘、另一次180秒采集及正常退出通过。10月20日已实测服务运行、PC置备、联网/四字段历史/影子、三查询及参数/授时；实际断连原因、跨会话计时回退与自主冷启动仍待验 |
| DEV-R06 / 剩余能力与统一候选 | 核定蓝牙Path5记录、动态密码/MF卡及权限/时段；补原T08～T11剩余实现。汇总R01～R05变更，统一核Boot ABI、ROM/RAM、栈及持久布局；形成一个完整候选和审查包 | 可追溯的范围清单、构建/包/恢复方案、资源报告；没有资料的锁控/BLE升级明确保留未交付，当前采用PC/J-Link网口板路线 | 未完成；相关测试卡、BLE操作资料及部分协议尚缺 |

## 测试任务

测试按“宿主软件 → 本机真实平台 → 统一候选 → 人工实物”推进。宿主合成来源使用独立测试身份；人工步骤按组给出，不在实物上盲试未知码或反复重发机械动作。

| 任务ID / 原计划对应项 | 主要测试步骤 | 通过标准 / 必留证据 | 方式 / 当前状态 |
| --- | --- | --- | --- |
| TEST-R01 / T00、T01、T02 | 宿主验证拆包/粘包、CRC错误、长度越界、未知命令及Sta2；现场被动记录语音、外壳状态与UART时间窗口，取得触发/恢复重复对照；发送侧问题按需采PB6到锁控RX | 未知帧有诊断但零控制副作用；语义有原始或可重复实物证据。只有接收环不能证明发送线波形；音频无法配对或采集中断须判未完成 | 两轮180秒释放/语音关联资格保留；修复后180秒采集178普通心跳通过，含116.356秒/116帧确认按住且人工无语音窗口，Flash不变和正常退出通过。没有独立恢复报告；宿主122项及历史失败保留，音频边沿/原始UART/TX波形仍未验 |
| TEST-R02 / T01、T02、T07、T08 | 按R02-MANUAL核首次/重复发生、人工ACK/CLEAR、清除后新事故及断网原ID重放、跨重启/乱序/未知时间 | 同一活动事故只更新最近时间、人工处理不虚构物理恢复，原ID/时间/模型及UI/API一致；合壳自动恢复不属当前完成定义 | 已接指定发生通知、人工确认/清除及离线原ID场景复用，当前候选其余负例/跨重启仍待验。TEST-R02-D转后续，不能借其缺证重开已完发生通知软件 |
| TEST-R03 / 扩展T01、T07 | 正常电池电压与仪表对照、无电池/未知来源、外接DC/USB、供电切换、合理变化/滤波；有可控台架条件再测低电触发和恢复；分别验证电压、百分比与充电字段 | 误差/阈值按标定合同验收；无电池不报0%冒充实测，电压不自动当SOC，外接电源不等于充电；保留通道/仪表/原值与平台历史 | 2026-10-21旧C函数全4096点复算与实际8条MQTT快照/绑定模型/影子/规则只读核对完成；真实ADC、电池电压/百分比及低电触发恢复未执行 |
| TEST-R04 / T04、T05、T07 | 每项单独核主动关锁、取消报警、蜂鸣/语音操作与恢复；同ID/过期/错误输入/忙/负ACK/仅ACK/超时负例先宿主验证；再按已核定命令观察一次实物动作。防拆条件仍在时记录停响后是否再次触发 | 正确终态与实际动作一致；未知结果不换新ID重试、不重复机械动作；声音、外壳条件、锁舌、门磁及平台告警分别取证，恢复原参数 | 命令入口7项及控制状态向量通过，完整AT32离线Python发现式测试116项通过；平台宿主测试52项通过（命令派发21、事件入站22、属性入站3、命令请求解析1、MQTT入站3、Kafka交接2）。这些用mock/内存目标，不证明当前在线服务或设备闭环。旧参考工程确认的UART02 `[1,0]` 只用于对照编码，不构成动作证据。实物CLOSE仍未获控制器应答，蜂鸣/语音/取消报警待人工验 |
| TEST-R05 / T00、T03、T09 | 核后台/Broker/接入服务与正常资格；冷启动后按既定PC流程恢复RAM身份、新鲜UTC/熵；核联网/三查询；断网、服务中断、重连、配置丢失、错误时间、队列满及积压恢复 | 设备状态与旧影子区别明确；消息ID/原始时间/正文及未知动作屏障不丢；2023来源保留隔离，不能改时冒充；记录复位原因/时点，不能把PC重新置备认作自主恢复 | PC恢复/置备/守护原44项及清理6项通过，全量122项通过；修复后的失败回执保存和180秒正常采集/清理已有实物复验。10月20日当前候选PC恢复、在线/四字段、三查询、5→6→5及授时已实测；旧来源对账及7点维护补录后队列3/9、余6；3条2023原始时间来源仍隔离，断连与重启原因仍待验 |
| TEST-R06 / T02、T04、T06、T08～T11 | 蓝牙/动态密码/MF卡真实开锁来源；专用密码/卡用户登记、时段生效/失效及撤销；15命令逐项正常/非法/重复/超时；资源/栈/长稳、包摘要/ABI/范围拒绝及业务页保留；末尾再评估恢复出厂/受控升级中断和恢复 | 每条命令和新增字段有独立结果，不从一个查询推全功能；密文及权限边界成立，不误删原用户；资源通过后再烧录。恢复出厂及升级中断先具备明确恢复条件和相应执行授权 | 容量守卫、离线包与更新计划23项通过；完整候选资源/运行峰值未测，蓝牙/动态密码/MF卡实物及剩余人工项未完成 |

每项测试回执至少记录候选/Boot摘要、模型快照、测试身份、前后状态、原始来源/commandId/messageId、是否人工配合、实际结果及恢复结果。失败、未运行、缺资料、待人工与通过分别登记；不能以“已开发”替代“实物通过”。

## 依赖与执行顺序

| 顺序／原归属 | 有限接续与前置 | 本轮状态 |
| --- | --- | --- |
| 1／DEV-R01 | 先核减已接解析与PC诊断，后续仅补固件必要分类诊断及既有读取入口；完成条件见本次代码表 | 确认缺代码；本轮只登记，不实施 |
| 2／DEV-R04/R06、R03、R05 | 五组输入/根因按本次清单处理；协议/卡/板级/故障事实齐备后，才补八命令、Path5、电池等确需适配，保留保守ACK/UNKNOWN | INPUT_REQUIRED／EVIDENCE_INSUFFICIENT；不盲改或触发实物 |
| 3／TEST-R05-S1-B及原矩阵 | R01/相关适配与输入成立后，在统一候选中只补必要验证，旧同输入证据复用 | NOTRUN；本轮不烧录/复位/测试 |
| 后续／R02-D、自主冷启/授时、BLE升级 | 按既有后续范围/所选交付模式另行冻结，不穿插作为当前通知功能前置 | 不自动恢复或新增工具 |

维持完整软件候选审查后再集中实物验收的原规则，不按诊断逐项烧录。本次只修正登记口径，没有新候选、测试PASS、SQL/ADR或部署授权。

### 当前执行清单（2026-10-20）

按工作包推进，下表是后续执行入口。每完成一个切片，记录实际交付、验证结果及下一切片；父任务仅在开发和对应平台/实物验收都完成后关闭。历史段落中的“当前固件”“下一项”按各段记录时间理解，以本表和最新实际回执为准。

| 顺序 / 切片 | 仍需到平台的能力或交付 | 当前事实与完成条件 |
| --- | --- | --- |
| 已完成基线 / R05 | online、doorOpen、unlockCount、bleConnected属性历史与影子；正常查询、延时和授时 | 当前候选四字段MQTT→历史→影子已对账；不重复据此宣称全部上行稳定。队列已从9/9处理至3/9，3条2023来源原文保留隔离；冷启动自主恢复与异常重启仍开放，异常重启定位按用户要求暂缓 |
| 已完成清点 / R01、R02～R06 | 本表与原上下行差异、15命令逐项对照 | 区分编码、已安装资格、真实平台及人工证据，不从模型存在推导支持全部功能 |
| 软件完成、实板待验 / R02-A | 旧来源模型迁移与v4维护/回退合同 | 方案、v5来源归属、离线单页计划及同候选恢复/回退拒绝已通过，见第四片；实板仍是原候选，3条隔离来源继续保留，缺v5候选时真实计划拒绝。实板迁移留到统一候选审查后，不删除来源或绕过转换失败 |
| B1/B2及B3在线验证完成 / R02-B | 防拆tamperNotice属性、事件、新模型和专用告警规则 | 独立类型7属性/5事件/15命令首次发布/绑定及实际平台告警闭环通过；B2已接通4个公开入口，完整MVC/真实PG与Redis验证权限、版本线、同类型转换、精确重放和权限撤销。B3已加载本地完整包，独立在线设备1.0.0→1.0.1后新版本CURRENT、旧版HISTORY_ONLY与原历史不变通过。下一片进入R02-C统一候选及迁移审查。实板不换型绕过守卫，变更与R02-C统一候选配套 |
| 发生通知上平台子项已验 / R02-C | 已安装候选的防拆通知、去重、离线重放及Console | 指定实板子项通过；不代表持续拆壳或自动合壳清警。R02父项未完成，下一片转R02-D1/D2及TEST-R02-D，不继续以人工清警代替恢复 |
| R03-A、B | 电池电压、供电来源；有依据后再加SOC、低电及恢复告警 | R03-A1来源/平台核对完成，发现旧算法全量输入恒定320、uint8存储变64、SOC恒0；当前仍无电池，ADC网络/分压标定与电池参数未核定。按下方A2→A3→B1顺序推进，不以3V3/12V冒充电池电量 |
| R04-A | 主动closeLock的设备回复与平台终态 | 已有超时/UNKNOWN失败，不能当作通过；先取得控制器完成合同再修改，不重复机械试碰，自动回锁不代替主动关锁 |
| R04-B、C | cancelLockAlarm、setBuzzer、playVoice下行与各自结果 | 逐条核协议、专用回复、停响/再次触发及参数恢复；与物理条件恢复和平台清警分开。未获得语音编号/允许集合时不盲发 |
| R06-A | 蓝牙连接/断开与蓝牙开锁记录、动态密码/MF卡记录 | bleConnected已有属性但真实BLE变化待验；Path5尚未映射开锁方法，动态密码/卡有编码但无当前实物验收。需实际来源与操作资料后补齐平台模型和事件证明 |
| R06-B | 密码/卡登记、时段、撤销及其命令终态；动作负例 | 现有15命令表保持逐条状态；专用测试用户/卡验证，不改删原用户。恢复出厂清除范围未核定，继续保留未执行 |
| R05剩余、R06收口 | 平台离线状态/断网告警、资源诊断、长稳、维护恢复 | 2026-10-21平台连接保留键规则与真实RJ45离线触发/自动恢复已通过，详见本页R05闭环记录；判离线窗口仍保留，不把旧online=true当在线。整机功能候选汇总后再核容量、包与恢复，不用容量测试代替功能通信验收 |

**R02-A第一片：拒绝边界复核。** 已核对`tl_lock_outbox_model`的非空模型冲突屏障，以及PC正常API证明器的来源模型一致性和隔离来源拒绝逻辑；新增回归覆盖“旧模型来源面对新绑定，读平台前拒绝且不改来源”和“转换失败/无消息的隔离来源不因新模型而释放”。这只完成迁移前的保护验证，没有完成迁移，也没有发布模型、启用告警或修改实板来源。下一片仍属于R02-A：确定新旧模型来源共存的持久格式及v4维护/回退合同，完成前不进入实板防拆发布绑定。

**R02-A第二片：离线预检与共存方案（已完成方案与预检，固件实现待下一片）。** 新增只读工具`jagonzn-device-sdk/at32/tools/outbox_migration_review.py`，输入一致的128KB双备份和目标模型版本，检查两页CRC/提交标记、代际回绕/歧义、条目长度/标志/CRC8、UUIDv7及重复ID、模型版本和v4签名，输出旧来源原ID/原UTC/原文摘要及非空模型冲突。工具不连接探针、不写Flash、不确认来源，也不输出可执行迁移镜像；`migrationExecutable=false`不因同模型或空队列而放行。检测损坏页时仅按既有双页合同选择有效页，不修复或初始化。

使用此前实际读回的`legacy-source-resolution-20261020-01/final-double-1.bin`与`final-double-2.bin`离线复核：有效代179、模型1.0.0、3条原2023来源；目标1.3.0存在非空冲突。再用摘要绑定的既有C解析/转换器交叉检查，来源ID、代际及3条转换失败隔离结果一致。这是历史备份验证，不声称本轮读取了在线板。回执`outbox-migration-review-20261020-01/review.json`及`c-manifest.json`；137项Python工具回归通过（含本片8项），见同目录`python-tests.log`。初次采集外部进程输出时遇到Windows GBK解码异常，已改用二进制捕获重新通过，并保存stdout/stderr原件；不以解码异常输出认领干净回执。固件源码未变，本片未重新构建C/ARM候选。

拟定下一片固件实现合同如下；**这是v5设计，当前固件仍只读v3/v4，不能把该设计当作可烧录格式**：

| 项目 | v5共存与维护合同 |
| --- | --- |
| 布局与容量 | 保持来源两页各1024字节、9条各96字节、身份摘要944～975、CRC1016及提交标记1020；不借用命令日志、缓存或减少来源容量 |
| 模型归属 | 页头40～72保存新来源使用的当前模型；988～993用三个小端uint16保存旧模型语义版本，覆盖现有验证器允许的0～65535三段，恢复文本时保持规范表示；994～1015保留。旧来源条目reserved=0，新来源reserved=1；其余值拒绝。旧来源96字节原件无需改动，新来源不得冒用旧选择器 |
| v3/v4迁移 | 初次模型切换仅在显式维护合同下生成v5：旧模型进入旧版本槽，既存条目全部保持原件；v4的976～987防拆去重签名原样保留，v3初始化为未知而不伪造发生。先验证新页正文，再最后写提交字；中断前旧有效页可读。迁移不得自动确认2023来源 |
| 运行层 | 初始化与重放都必须按条目选择模型；不能只修改`tl_lock_outbox_model`后继续用`features.model_version`重建所有消息。旧来源未知时间仍隔离，新防拆来源使用当前版本。平台绑定与历史版本资格分别核对；旧来源不因保留在板上就取得CURRENT资格 |
| 再次换版 | 两版本槽不是任意多版本能力；旧来源仍在、第三模型版本无法表示时明确拒绝，不能覆盖旧版本槽。若旧来源全部已获完整业务证明并确认，才另行规划版本槽推进 |
| 维护工具 | 先扩展C解析、来源清单、正常API证明和维护计划到明确v5合同，再开放迁移；现有仅v3的OPEN人工对账器继续拒绝v4/v5，不放宽格式号绕过校验。新工具绑定双备份、目标/候选摘要、设备身份、页代际和写入范围；具体实板写入另经候选审查与授权 |
| 回退与恢复 | v4/v5均不得直接启动只识别v3的旧应用；同候选中断恢复保留业务页。历史整片备份仅证明历史状态可恢复，不可覆盖后续新来源。回退先取得最新一致双备份并核全部新来源及签名；无无损兼容转换证明则拒绝降级，保持可读当前格式的固件，不能通过清空来源恢复表面可用 |
| 验收 | v3/v4→v5读取与迁移、原条目逐字节一致、两模型重建原messageId/UTC/正文、第三版本拒绝、满9条、签名保留、双页代际/每字节中断及错误选择器先宿主；再汇入统一候选检查。平台发布绑定及防拆实物仍属后续R02-B/C |

本片关闭“迁移方案及只读预检”子项，**DEV-R02和R02-A固件迁移尚未完成**。下一片：实现上述v5来源归属、运行层选择和维护拒绝合同，并做宿主中断/重放回归；通过后再进入R02-B平台模型与规则，不转去重复查询、授时或容量试验。

**R02-A第三片：v5来源归属与运行层实现。** 在源码中实现v3/v4/v5读取和v5双模型保存，新增显式`tl_lock_outbox_migrate_model`维护API，以已打开来源页、非空队列、既有设备身份及精确代际为前置；普通初始化/置备仍不自动迁移。首次切换保留所有既存96字节条目，旧语义版本写入988～993，v3未知防拆签名初始化为未知、v4签名原样保留；新来源选择器为1。写入仍使用非活动页、正文读回、提交字及整页核对，格式/CRC/非法选择器/扩展区污染均拒绝。新`tl_lock_outbox_source_batch`由条目选择模型，运行层和C来源清单改用此入口，不再由当前配置重标旧来源。旧模型归属保持并不表示平台自动接受旧模型入库；正常API证明器的CURRENT限制未放宽。

v5继续限制两个模型槽：旧来源未清或槽推进尚未审查时拒绝第三版本；即使队列已空，普通置备也不隐式重用槽或降回v3。防拆去重不因迁移清零，未知时间来源保留并禁止转换，容量仍为9条。PC只读预检已扩展v5，逐来源列出模型与选择器，同步报告第三版本/空v5槽推进冲突，仍不产生可执行写入镜像。原OPEN对账的Python计划器与C离线引擎均明确拒绝v4/v5，本片没有把通用解析器新增格式当作旧维护工具的写入资格。

**验证与范围。** Windows/WSL完整C宿主回归含ASan/UBSan，在通用临时缓存和固件单来源临时缓存两种配置验证：v3、v4各两个物理页方向、每次1025个写入截断位置，共每配置4100个迁移中断位置；旧来源条目逐字节、messageId/UTC/JSON完全一致；新模型来源跨重启、运行层实际提交模型、v4签名、2023隔离、满9条背压、最大`65535.65535.65535`旧版本、第三版本/坏选择器拒绝均通过。C清单验证一份合成v5页中两条来源分别重建1.2.0/1.3.0；这两个版本只是合成测试输入，不是平台发布记录。Python发现式141项通过，含只读v5边界和旧OPEN工具双侧拒绝。回执位于`outbox-model-v5-host-20261020-05/host-receipt.json`、同目录`runtime-vectors.log`/`runtime-single.log`/`v5-manifest.json.log`，Python日志`outbox-model-v5-python-20261020-02/python-tests.log`。

首次宿主编译因测试误用不存在的状态字段失败，已修正；第二轮在源码仍变更时被一致性门禁拒绝，未认领通过；第三轮因测试夹具只允许单个输出参数而未生成旧清单失败，已修正为兼容双输出。上述失败目录01～03保留，04首次完整通过，05为最终源码复验；不把失败或中断回执覆盖成通过。本片没有生成ARM升级候选、连接探针、迁移实板、换绑平台模型、启用规则、确认/删除实板来源、提交或推送；模拟中断不等于真实断电验收。

本片关闭“v5持久来源归属与运行层宿主实现”子项。**下一片仍为R02-A维护交付**：将显式C迁移API接入可审查的离线维护计划，绑定当前候选能力、双备份、设备身份、来源原件、代际和允许写入页；补旧固件回退拒绝与同候选中断恢复证明。该计划通过后才进入R02-B模型发布/绑定和规则验证，不把本片源码能力继承到当前实板。

**R02-A第四片：离线维护计划与回退保护（软件完成）。** 新增`jagonzn-device-sdk/at32/tools/native_outbox_migration.py`及`jagonzn-device-sdk/at32/tools/outbox_migrate_host.c`：C引擎只修改内存备份，复用固件显式迁移API；Python独立计算允许的新页并核对整片，只准改非活动来源页1024字节。计划绑定一致128KB双备份、设备/项目UUID、原设备密钥域摘要、旧/新模型、源代际、探针序号、候选应用/Boot/包/构建回执/源文件及C引擎摘要。设备ID与密钥域摘要的关联由显式身份输入提供，本片未连接平台重新确权；这不是写入权限或签名授权。全部来源条目、ID、原UTC、模型归属、原文摘要和命令日志保留，不确认来源、不改平台绑定。

新构建回执声明来源读取格式3/4/5和对应C源码摘要，打包时随应用及构建回执摘要绑定。旧回执未声明时保守按v3能力处理，不能手工给旧实板镜像补字段认领v5。迁移计划要求已安装应用/Boot与具备v5能力的审查候选一致，且能力源摘要与实际迁移引擎共享C源码一致；同时支持迁移前格式和v5才可规划。未构建的新源码不会因此被当作已安装固件。

**回退与中断。** 原PC升级计划此前只保留业务页，未核目标应用读取能力；本片给更新和同候选恢复路径增加有效来源格式检查。v4/v5不能被无对应能力声明的包覆盖；非空但无有效来源页也拒绝，而非用擦空页绕过。新增来源迁移恢复计划仅接受同候选/原计划/探针/身份、最新一致双备份、原页或可解释的逐字节写入前缀；候选区域、其他业务页或后续来源变化立即拒绝。已经完整写入时返回零写入，不自动重试、复位或执行Flash写入。历史整片备份不能作为覆盖新增来源的恢复依据。

**本轮验证。** 152项Python发现式回归通过，含实际C迁移引擎的ASan/UBSan编译运行、单页范围与越界反例、v4签名/代际回绕、身份和能力不匹配、两侧格式支持、旧包降级拒绝及1025个迁移恢复截断位置；另实际运行CLI生成合成审查计划。固件C/运行层与上一片最终宿主回执源码相同，本轮没有重复认领新的ARM构建或实物通过。回执位于`outbox-maintenance-20261020-01/python-tests-final.log`、`synthetic-cli.log`、`synthetic-plan-sample.json`，合成CLI输出位于同目录`synthetic-cli-only/`，均不是实板候选/烧录授权。

历史双备份另经当前C迁移引擎交叉验证，3条2023来源的完整条目与模型归属保持、其他区域不变；但实板当前候选缺少v5能力，真实维护计划按预期拒绝，**未生成真实可执行迁移计划**。见同目录`historical-backup-review.json`，此验证没有访问在线板，没有将离线格式预览落成可烧录的旧应用/v5混合包。早期150项回归日志保留，新增能力回归后的最终结果为152项。

R02-A的**软件及离线维护交付完成**，实板迁移、统一ARM候选、对应烧录审查和实物恢复仍待后续整机候选；DEV-R02父任务不关闭。下一片推进**R02-B：独立测试身份的新模型发布/绑定合同、属性/事件入库与防拆专用告警规则**；先验证隔离平台链路，不换绑或迁移当前实板，不再返回查询/授时或容量试验。本片未连接探针、烧录、复位、操作锁具、提交或推送。

**R02-B1：独立身份的真实平台防拆闭环（通过，非实板验收）。** 新增`jagonzn-device-sdk/at32/tests/platform_tamper_cases.py`，沿用实际C转换器/客户端、锁定BearSSL、TLS1.2、EMQX及正常API，不写业务数据库。专用类型`jg_m01_tamper_r02b_01`保留原定义并发布7属性/5事件/15命令，专用设备`jg_m01_tamper_host_01`只使用自己的DPAPI凭据。该新类型的首次冻结版本实际为1.0.0，模型ID`b2e073fe-e4be-4f96-8d37-43290da3f298`，摘要`38ee6e40202a363febdfd891d7942ca0aeae3e0fcde429668bab086140650ef1`；不是此前假设的原类型1.3.0，也不是原实板升级。发布后新增定义被正常API以409/30005拒绝，原实板类型/冻结模型前后完全一致。

成功运行窗口内，C由3条独立合成原记录生成3个`tamperNotice=1`属性和3个`tamperNotice`事件；属性历史、影子、事件列表/详情、冻结模型ID及原UTC一致。另由正常API逐条证明sourceRecordId、事件messageId/正文、属性处理日志精确messageId及完整历史窗口，3来源均通过；没有确认或删除实板来源。专用`LockTamperNotice`规则的实际生命周期通过：仅事件不触发属性规则；首个发生属性激活；活动期间后续通知及精确重放保持同一事故，ACTIVATED只出现一次；普通门磁及宿主重连不清警；ACK保持ACTIVE；手工清除后旧已处理消息不重新建事故，影子仍保留发生值1；新ID/新发生时间通知创建第二代告警。没有发送伪造恢复值0，不认领自动合壳恢复或独立新物理事故。

专用规则ID`01a15759-fbeb-7303-9d2f-8f46cd8e0bad`没有通知绑定，新设备没有APP通知受众，Webhook确认关闭，通知投递意图API为0。测试结束后仅手工清除本轮测试活动告警、停用该规则、关闭自有TLS桥；原实板模型不变，未向其下发任何命令。测试历史保留，控制台若筛选“活动告警”不会把这些已清除测试记录显示为当前事故。

**验证回执与修正。** 最终`tamper-platform-20261020-03/platform-receipt.json`通过，摘要`summary.json`、3来源证明`exact-source-proofs.json`和全部C收发JSONL/正常API事实保留；156项工具回归见同目录`python-tests-final.log`。01首轮因WSL经Windows网卡连接时实际来源是192.168.1.99而非172.19.128.49，被专用TLS桥来源限制阻断；只校正测试桥的单一允许地址，未放宽Broker认证/ACL或现有实板TLS入口。02已发送事件但旧校验器对“只有事件、尚无属性”的null影子报TypeError；已允许仅事件场景的空影子，属性已上报而影子为空仍拒绝，补回归后03全链通过。01/02失败回执、02已接受事件历史不删、不改为通过；上述3属性/3事件只计最终成功窗口。平台宿主驱动和判读器已补kind5映射，固件生产C未改，本片未生成新ARM候选。

**R02-B2实施前缺口（历史记录）。** 当时运行服务OpenAPI（`tamper-platform-20261020-02/runtime-model-api-surface.json`）和当时源码都只有草稿首次发布及latest读取，没有同类型版本发布/设备绑定转换的公开写入口；后端已有`ThingModelVersionService.publish`与`ThingModelVersionBindingService.bind`应用服务。普通Device更新禁止已绑定设备换型，本片没有绕过，也没有用直接SQL发布1.3.0或修改旧冻结模型。下一片围绕现有应用服务补正常控制面入口及项目权限、完整模型快照、版本线、同类型绑定、幂等/冲突和旧历史保护回归，再在独立身份验证升级。R02-B1关闭，R02-B2与DEV-R02父任务保持未完成；Console视觉、实板防拆、统一候选及人工测试继续保留后续资格。


**R02-B2：公开模型控制面与权限、幂等（软件及独立容器集成通过）。** 新增控制器（安智云（jagonzn-service）平台 `jagonzn-service/src/main/java/com/things/link/device/api/controller/ThingModelControlController.java`）及控制面编排（安智云（jagonzn-service）平台 `jagonzn-service/src/main/java/com/things/link/device/application/ThingModelControlService.java`），复用既有发布/绑定服务，新增精确版本号仓储读取，不新增业务表或绕过冻结模型。公开入口如下，均位于`/api/v1/projects/{projectId}`：

| 方法和后缀 | 合同 |
| --- | --- |
| POST `/device-types/{typeId}/thing-model-versions` | OWNER/ADMIN发布完整properties/events/commands快照；规范版本线/变化级别沿用既有校验。首次201；同类型/版本号、级别、完整正文相同返回原身份200；异正文或级别409，旧冻结快照不改 |
| GET `/device-types/{typeId}/thing-model-versions/{versionId}` | 项目成员读取精确类型的冻结身份与完整快照，禁止跨类型读取，响应no-store |
| GET `/devices/{deviceId}/thing-model-binding` | 项目成员读取当前绑定及不可变身份，响应no-store |
| POST `/devices/{deviceId}/thing-model-binding/upgrades` | OWNER/ADMIN提交expectedCurrentVersionId、targetVersionId、稳定transitionKey；设备行锁内核旧指针，只允许同类型向前升级。服务端生成生效时间，拒绝客户端额外effectiveAt/转换类型；精确重放原转换，换目标/旧指针/降级冲突 |

Controller及应用编排均先核项目角色；普通APP事务按项目权威租户建立双轴RLS。两个POST由持久领域身份去重，不使用公共Idempotency-Key响应缓存，避免相同头/正文重放此前成功结果而绕过新权限。设备普通更新的换型守卫、旧模型/历史来源、十分钟HISTORY_ONLY边界均未放宽；本片不提供回滚、清空来源或设备命令入口。

**实际验证。** `r02-b2-final-08.log`：52项设备模块测试、1项领域幂等过滤测试及1个完整MVC集成场景通过（不把辅助进程退出夹具计为业务用例）。集成测试（安智云（jagonzn-service）平台 `jagonzn-service/src/test/java/com/things/link/bootstrap/device/model/ThingModelControlHttpTests.java`）使用独立PG/Redis、真实登录/项目切换、完整安全与MVC过滤链及`jagonzn_app`角色/RLS；仅账号/成员/项目夹具和撤权使用fixture owner，版本发布/设备创建/绑定升级全部经正常控制器，不直接写dev业务表。独立设备默认绑定1.1.0后升级1.1.1；验证匿名401、VIEWER写403/读允许、OWNER发布与ADMIN升级、同键相同JSON、异目标/旧指针/降级/跨类型拒绝、旧1.0.0快照完全不变、后续版本存在时重放旧发布、撤销ADMIN后持有效旧Bearer及相同幂等头仍403；数据库仅1条UPGRADE，两个新POST公共缓存记录为0。这是容器集成，不是当前8080网络HTTP或实板通过。

集成07发现首次响应纳秒时间与PG微秒持久值不同，重放JSON不一致；已将公开升级的服务端时间限定为微秒，08整场复验通过并补精度回归。首轮及02因本机JDK Windows socket临时目录导致selector回环失败，03遇到共享构建目录类文件缺失，04～06仍在应用上下文初始化被selector阻断；改用本轮进程级短socket目录后07进入业务断言。失败日志保留，不计通过。测试未替换Redis/认证为mock来规避隔离校验。

**契约与范围。** 根唯一生成器已通过82项OpenAPI契约测试，并同步`docs/openapi.json`及Console/Webapp生成类型；回执`r02-b2-openapi-02.log`。首次契约运行发现新JavaDoc参数标签需逐行声明，以及既有4个模拟器工具路由未列入结构基线；已仅补齐其中文契约注解/分类，不改变模拟器执行逻辑或降低门禁。生成OpenAPI摘要`7f91e85f972d7a77a30311e8478581291cd4386131e9623960ffa34058a4b250`，两端类型摘要均为`45312804cea556f7d1ae6a2dbe1918b0878e7823044cce9bfe28055c51788136`。证据统一位于忽略目录`.private/at32-validation/`，摘要回执`r02-b2-receipt.json`；旧失败`r02-b2-openapi.log`不覆盖。全仓文档门禁（含Java文档一致性与Maven构建）通过，见`r02-b2-docs-gate.log`；`git diff --check`通过，见`r02-b2-diff-check.log`。未执行的后续资格不由契约生成继承。

**接续。** R02-B2公开接口开发、权限和幂等软件切片关闭；DEV-R02父项保持未完成。当前8080服务未重载本片，原实板和B1独立在线设备未换绑，本片未操作探针、烧录、复位、开锁、提交或推送。下一片按R02-B剩余项，在当前本机服务加载本片后，通过正常公开API验证独立在线设备的同类型版本升级及升级后属性/事件/告警与旧历史归属；通过后再推进R02-C统一固件候选、来源迁移审查与对应实物验证，Console可视核对亦保留。


**R02-B3：加载本机完整包及独立在线身份升级后的摄入闭环（通过）。** 本轮先保存实板类型/设备及独立设备基线，再停止已核定的本机8080旧进程，以已有本地配置启动本轮完整JAR；应用包SHA256为`74c336305c01bfba6a2a123973a9ab1b026b55832166a037e5f9be8fe709040d`，未改数据库/EMQX配置、鉴权、TLS或实板固件。启动记录位于`r02-b3-platform-01/runtime-start.json`与`runtime.log`，四个公开入口的实际运行目录见`runtime-api-surface.json`。原进程虽已能列出新入口，本轮仍以明确包摘要启动绑定代码身份，不仅凭OpenAPI存在认领加载。

新增在线模型升级验证器（`jagonzn-device-sdk/at32/tests/platform_model_upgrade_cases.py`），复用B1独立设备`jg_m01_tamper_host_01`和类型`jg_m01_tamper_r02b_01`。通过正常公开API发布1.0.1 PATCH并将设备从1.0.0显式升级；新模型ID`01a157fe-58d4-759f-b6c6-32102b265f0e`，转换ID`01a157fe-6130-7bce-83d3-dcbef6ebb6e4`。本轮PATCH使用相同完整冻结快照，7属性/5事件/15命令及摘要不变；验证的是新冻结身份/绑定与解释资格，不声称新增功能或原实板1.3.0已发布。发布和升级均精确重放，响应身份、生效时间完全一致；旧快照仍逐字段相同。

实际链路为带ASan/UBSan的生产C转换器/客户端、锁定BearSSL、独立TLS1.2桥、现有EMQX及本机8080正常摄入API。1条新版合成记录产生1个属性消息和1个防拆事件：先发事件可查列表/详情、模型ID及CURRENT资格，但不触发属性告警；再发属性后历史数值/原UTC/模型归属与影子一致，专用规则新增1代ACTIVE告警；精确重放不增加属性/事件历史或告警。仅手工清除本轮测试事故，影子仍保留发生值1，不伪造恢复值0。

随后在服务器转换后的十分钟窗口内，用旧1.0.0生成另一条新ID、较晚发生时间的合成记录，产生1属性/1事件。事件保存旧冻结模型、原UTC/正文且资格HISTORY_ONLY，属性历史保存旧模型；影子响应完全不变，已清除事故未再激活，也未生成新事故。升级前已有4条事件的详情逐条与原基线一致，旧模型快照不变。此窗口内旧版历史接收不等于旧来源取得CURRENT或可以被PC自动确认；没有确认/删除实板来源，窗口到期边界仍沿用B2核心测试，不把本轮短时观察认作十分钟后实测。

**回执与收尾。** 首轮实际在线运行即通过，`r02-b3-uplink-01/receipt.json`保存三阶段、全部消息/属性/事件/影子及告警事实，原件SHA256为`6d7ae478a5e9ac5a14181d58731ae426974df789988cde7f011f124f20d632b6`；摘要及运行环境回执在`r02-b3-platform-01/summary.json`、`test-01.log`。独立规则无通知绑定、无APP受众、Webhook关闭，通知投递意图0；测试后清除本轮事故、停用该规则、关闭本轮TLS桥，保留历史与升级后的独立绑定。原实板当前绑定和类型最新冻结版本前后相同；未向实板下发命令、烧录或复位，未提交或推送。本地服务保持运行。156项现有Python工具回归通过，日志`r02-b3-platform-01/python-tests.log`；本轮未修改Java生产实现，文档门禁使用`--skip-maven`通过（不重复认领上一片Java回归），见同目录`docs-gate.log`；`git diff --check`通过，见`diff-check.log`。

R02-B公开控制面及独立在线身份链路切片完成，DEV-R02/TEST-R02父项不关闭。下一片为**R02-C统一固件候选及来源迁移审查**：将v5双模型来源实现与当前应用整合、构建完整候选，绑定候选和新鲜双备份准备可审查迁移计划；对应烧录授权后再集中执行实板防拆发生/去重/离线重放、确认/清除/再次通知及Console核对。持续状态及独立恢复帧仍缺证，不能实现自动合壳清警或声称tamperActive已验收。


**R02-C：统一v5候选构建及来源迁移审查（离线通过，未烧录）。** 采用匹配Keil ARMCC5.06u6 build750、锁定BearSSL、Boot11-02精确共享ABI、门磁关闭电平1及原七单元紧凑/跨模块配方，完整整合v5双模型来源和既有心跳快照、控制/事件/持久上行能力。最终候选15、复建16的BIN完全一致，AXF/HEX/BIN一致；应用65428/65536字节，余108；静态RAM32184/32768字节，含原8192字节栈、余584，运行峰值未验。Boot仍8160/8192，缓存49683/51200，原分区/9条耐久来源/安全校验未缩减。应用SHA256 `d460365359f9b5febaa5c9cafd3d9661b127ddd911bf028114b91fdb612fc700`，包SHA256 `f64a13275893f66abeb273982eff70a1e0b510f929e0b08e6e6048002965dff9`。

首轮引用历史失败Boot目录被制品门禁拒绝，改用已完成的Boot11-02；原O3统一链接65724字节超188。小端版本槽有界复制先减少44字节，来源页32位整数改为小端memcpy并保留逐字节回退后又减少252字节，最终进入原64KB应用区。全局O1/O2、板级、便携组合及若干依赖级别比较未通过或未改善，均未保留到最终配方；失败01～14日志保留，不改成成功。复制不依赖指针强制转换或放宽页边界，CRC/提交字/模型/条目校验均保留。

**验证。** 当前源码的156项Python回归通过；完整Windows/WSL ASan/UBSan宿主通过，包含通用/单来源临时缓存两种配置、v3/v4→v5条目逐字节与原ID/UTC/JSON、两模型重建、满9条、第三版本拒绝和迁移中断。实际包另经C Boot/解压核验：70组有效向量、100组畸形输入、2817处恢复截断通过。强制逐字节整数路径的独立ASan/UBSan C迁移结果与小端复制路径完全相同；来源迁移恢复另复验1025个单页截断位置。宿主01的lost-PUBACK场景TLS54/peer reset失败原件保留，未改源码的02全量通过，不认定已修复该瞬态根因。证据为`r02-c-candidate-15/16`、`r02-c-host-02/host-receipt.json`、`r02-c-python.log`、`r02-c-package-host-01/receipt.json`及`r02-c-review/simulation-verification.json`，均位于`.private/at32-validation/`。

**来源审查及后续次序。** 离线包绑定代179、模型1.0.0、3条2023来源的历史一致双备份，仅作比较；没有读取当前板。历史升级预览保持末尾4KB业务页，之后以该预览模拟“新候选已安装”生成v3→v5迁移审查：代179→180，仅非活动来源页1024字节改变，3来源的原条目/ID/UTC/模型归属完全保留。模拟目标1.1.0只是原类型新增防拆的待审MINOR提议，尚未发布，不能将B3独立类型1.0.1冒用为实板目标。原旧应用输入因来源能力与新候选不匹配被拒绝；**没有真实可执行迁移计划**，不能把模拟文件直接写入实板。必须在对应候选获准写入、整片核验并取得已安装同候选的新鲜双备份后，再结合已发布精确目标模型、平台/配置切换顺序生成真实单页计划。旧2023来源仍隔离，不自动确认；v5回退禁止使用无读取能力的旧应用或覆盖后续来源的历史整片镜像。

本片审查入口为`.private/at32-validation/r02-c-review/REVIEW.md`及`unified-review.json`；历史升级预览`r02-c-historical-update-preview`、明确模拟迁移`r02-c-staged-simulation-migration`不是烧录授权。R02-C候选及离线审查子项完成，实板/Console/栈峰值及DEV-R02父项继续开放；持续防拆和独立恢复码仍缺证。未连接探针、烧录、复位、变更平台实板模型或确认来源，未提交或推送。下一片先核精确目标模型与切换顺序，统一候选获对应授权后再做新鲜备份及集中实板验证。


**R02-C续片：精确目标、切换顺序及单页执行入口（离线完成；实板阶段B迁移、模型切换及本片上报验证通过）。** 正常API重新核对原实板类型和当前绑定均为1.0.0；从其真实冻结快照构造1.1.0 MINOR发布请求，原6属性/4事件/15指令逐项保持，仅加入B1已验证的tamperNotice属性/事件，变为7/5/15。规范请求JSON摘要`9416d6922b2ebeabfa55dad20369aa8923bd201283a945f96dba72b44fbee511`只是审查输入摘要，不冒用服务端PG JSONB摘要；目标尚未发布，实板绑定未变。RAM资格候选仅由2060增加防拆位至18444、模型改1.1.0，OPEN保持关闭，104字节features的ready仍为0，未写RAM或生成含秘密配置。

现场负责人确认温度、供电、接线及空闲后，仅尝试只读双备份。首次被既有电压门禁拒绝，第二次只记录VTref＝3.683V后再次拒绝；均未读取Flash、写入或复位，既有2.8～3.6V阈值未改变。负责人随后明确先完成离线审查，本片不再连接探针。证据`r02-c-switch-fresh-01.log`与`r02-c-switch-voltage-01/voltage-receipt.json`；没有以旧备份冒充本轮新鲜备份，也没有可批准的当前整片写入摘要。 负责人随后要求继续下一片，受控复核一次仍在同一电压门禁停止，见`r02-c-switch-fresh-02.log`；本次异常未保留数值，不将上次3.683V冒充新测量。Flash仍未读取或写入，继续等待现场万用表核对。

顺序审查明确：阶段A在新鲜一致双备份及对应批准后安装统一候选，业务四页保留、整片核验后保持CPU暂停；此时不先按旧模型启动。随后正常API发布精确新模型但不换绑，在已安装同候选且暂停的状态再读一致双备份、生成来源迁移计划。阶段B需独立批准计划规范JSON摘要和目标整片摘要，只迁移非活动来源页、整片读回后继续暂停，再以精确旧指针和稳定transitionKey换绑平台，最后明确受控复位及1.1.0 RAM置备、时钟/随机源新取、ready最后设置。绑定/迁移/配置不同步、请求结果未知或任一步读回不符都停止，不运行模型不匹配配置，不自动恢复旧应用。旧2023来源保持隔离；本片不以十分钟HISTORY_ONLY窗口自动确认旧来源。

审查发现现有通用烧录器刻意禁止业务页，不能拿整分区入口执行迁移；新增单页迁移执行器（`jagonzn-device-sdk/at32/tools/native_outbox_execute.py`）及测试（`jagonzn-device-sdk/at32/tests/test_outbox_execute.py`）。执行前独立重算迁移计划、候选/引擎能力与原来源，核对两个批准摘要/探针；暂停后再取双备份并与批准原件一致，仅专用子类可加载一个已核定非活动v5来源页，通用写权限不扩大。页及整片读回、CPU暂停均须通过，失败不重试、不复位；不自动换绑、置备或确认来源。J-Link全页加载顺序未验证，不把1025个前缀模拟继承为真实掉电资格；旧有效页始终不写，后续异常恢复仍基于新鲜状态和显式审查。

10项执行器测试使用实际C迁移计划及内存探针，覆盖批准/身份/新鲜双备份拒绝、引擎/邻页篡改、坏CRC和地址范围、读回失败单次停止、异常运行后暂停与通用入口仍禁写业务页；全部工具发现式回归166项通过，日志`r02-c-switch-review/python-tests-final.log`。既有分阶段模拟另通过新执行器的纯验证入口，无探针实例或实际写入；候选C/应用BIN未改，沿用上一片明确摘要，不重复认领新的ARM或实板通过。

离线审查入口`.private/at32-validation/r02-c-switch-review/REVIEW.md`，结构化材料`switch-review.json`、精确请求`proposed-publication-request.json`、原快照/绑定基线及未就绪features均保留同目录。实板安装/迁移授权、当前双备份、真实新模型UUID/摘要、人工及Console验收仍未完成；未提交、未推送。下一步待现场电压得到核对并满足门禁后恢复只读备份，再据新鲜原件生成阶段A可批准计划；当前不请求对历史/模拟目标强行写入的批准。

**R02-C阶段C：实板告警生命周期及离线防拆重放（2026-10-20，本片范围通过）。** 沿用已安装应用`d460365359f9b5febaa5c9cafd3d9661b127ddd911bf028114b91fdb612fc700`、Boot11、1.1.0冻结模型及18444资格，不烧录、不显式复位、不派发机械命令。对原告警`01a15856-959c-7ccf-887c-229c17898c4b`经正常API确认后为ACTIVE/ACKNOWLEDGED，人工清除后为CLEARED/ACKNOWLEDGED、clearReason=MANUAL；生命周期历史保存。原精确消息重放后仍CLEARED，未重新激活。

初始队列8/9。先逐条以精确消息日志、完整属性时间窗口、事件ID/CURRENT模型核实3条已入库的新来源，保留完整Flash备份，再通过固件确认邮箱释放，不删除平台事实。第一轮释放一条成功、第二条返回已完成的BUSY(-6)，未把失败认作成功或盲目重发。保存原失败后重新读取来源并重新证明，使用同一ARMCC生成只读结构偏移（runtime尺寸4584，batch.count偏移2760、published偏移4488，与已安装map核对），等待批次空闲，用新序号3/4完成剩余两条；没有修改固件。维护后5条隔离来源完整保留：3条1.0.0历史来源及2条1.1.0异常日期来源，ID/原时间/正文/模型归属不变，Boot/应用/命令日志不变，队列5/9。

负责人再次按住开关10秒后松开并确认语音，形成来源`01a15866-93ad-72c8-93c2-e4b1afd9f869`，对应新告警`01a15866-94c7-7399-8178-c92803c169e3`为ACTIVE/UNACKNOWLEDGED；属性/事件精确证明通过，旧告警保持CLEARED。随后确认并人工清除第二个告警，为离线新事故建立基线。

第一次现场拔线实际拔的是J-Link USB、RJ45仍接着：出现探针不可用但MQTT仍更新，未把它当断网测试通过，也未触发离线动作；负责人澄清后恢复J-Link USB并真正拔RJ45。设备侧boardPhase3/clientPhase1、32秒无新MQTT报文，来源基线6条，确认实际离线。同期平台设备status仍ONLINE，作为失联判定延迟线索保留；本片没有测足所有配置超时窗口，不能据此认定在线状态缺陷已定位或断网告警已验收。

真实断网时再次按住/松开有语音，形成来源`01a1586d-334c-7b9e-96d1-8a67749c8adc`，发生时间2026-10-20T08:28:34Z；7条队列的两份完整Flash读回一致。接回前核对该来源可转换为属性及防拆事件，平台事件404、对应时间属性历史为空，MQTT未见这两个消息ID，原来源保持。接回同一网线后设备自主恢复，未重新置备或显式复位；按原来源ID、消息ID、发生时间、正文、1.1.0模型及CURRENT资格入库，形成第三个告警`01a1586e-dd1f-7da4-8de3-7b1356fa3613`为ACTIVE/UNACKNOWLEDGED。重复完整批次补报后仍只有这一新事故，总3个防拆事故中前2个已确认/人工清除，1个ACTIVE留作后续Console核对。重连前后完整Flash逐字节一致，离线耐久来源仍在；5条隔离原件保持，当前队列7/9。不把按住或停响解释成独立恢复，不自动合壳清警。

证据统一位于忽略目录`r02-c-alarm-lifecycle-01/`：receipt、source-maintenance及已知BUSY失败、source-maintenance-02、second-occurrence、actual-offline-link-confirmation、offline-pending-verification、offline-replay-verification、前后双备份及summary；实际MQTT持续记录在前片`r02-c-live-switch-01/mqtt-uplink.jsonl`。本片仅本机实物/API验证和文档登记，无产品源码变更；文档门禁使用skip-maven，Java资格沿用同源码前片，不认领重复运行。未提交、未推送。下一片按R02剩余项核对Console属性/事件/影子与告警展示，再按R05核查在线状态失联窗口和断网告警；跨重启、独立恢复协议、栈峰值及电池/低电继续开放，父任务不关闭。

**R02-C阶段D：Console展示与ONLINE延迟复核（2026-10-21，本片范围通过）。** 使用当前Windows本机Console3006及API8080，读取既有实物回执，不连接J-Link、不操作设备、不下发命令或清除告警。API当前绑定仍为1.1.0，设备为OFFLINE；影子保留上次采集online=true及tamperNotice=1，二者分别是连接事实和历史采样，不能强制把历史online改成false。浏览器原先打开的页面仍缓存旧ONLINE，刷新后与API一致；接入诊断显示最近一次2026-10-20T10:20:44.240849Z、keepalive_timeout，此次断开不是此前RJ45测试的tcp_closed事件。

发现真实展示缺口：类型属性接口仍为原6项，后台影子已有tamperNotice，但Console按旧类型定义选择当前值/实时订阅键，遗漏新增防拆字段；信息页事件定义同样只读旧类型。修复为设备详情先读取设备实际绑定，再按精确版本UUID读取冻结快照，验证设备/类型/版本/摘要一致；不读类型latest、不回退到旧定义。类型编辑等未传设备ID的调用仍读取原类型定义，未改变后端、已发布模型或存储事实。名称沿用同key展示元信息，数据类型、流向、量程、枚举和事件参数/级别从冻结快照投影，新key没有展示名称时显示原key；未知快照失败不伪造字段。信息页标注绑定模型事件定义，并提示上报采集值不替代当前连接状态。

真实Chrome界面核对：修复后的Reported六个已采样值与API影子逐项相等，tamperNotice=1、采集时间2026-10-20 16:28:34、来源版本UUID及接受序号4406可见；未采样passwordTrialNotice不造值。原始防拆历史有08:03:51Z、08:21:20Z、08:28:34Z三点，值1、NUMBER、模型1.1.0及原UUID一致。离线事件详情保留发生08:28:34Z、接收08:30:23.052Z、原消息/来源ID、Path8/Sta1及CURRENT；信息页列出5个绑定模型事件。告警页显示3个防拆事故，其中2个已确认/清除、1个活动/未确认，旧异常开门历史仍在；没有在UI进行确认/清除/下发等写动作。

**失联延迟结论。** 仅查询该设备既有连接事实，实际RJ45测试对应连接断开记录为2026-10-20T08:27:30.515374Z、tcp_closed。此前设备侧断开/平台ONLINE读回在08:27:17.557Z，后台断开事实晚12.958秒；最后捕获PUBLISH在08:26:45.478Z，距断开45.037秒，后续重连事实为08:30:22.447404Z。结合台架TLS入口两向socket空闲超时45秒，时间线与入口超时后关闭TCP吻合，该归因是代码和事实支持的推断，不把最后PUBLISH当作全部TCP/PING字节。固件CONNECT keepalive为30秒，当前EMQX multiplier1.5、检查间隔30秒；MQTT在线状态由connected/disconnected事实驱动，不使用HTTP/CoAP专属300秒活动窗口。32秒仍ONLINE不足以认定永久卡在线；既有事实已证明随后转离线。此处不改变超时、不把台架45秒当公网原生TLS固定保证，也不认领断网告警规则已验收。

验证：新增绑定快照API用例覆盖新增字段、原定义删除、类型编辑不变、身份/摘要错配及畸形快照拒绝；相关设备会话、属性/事件视图和类型目录合计65项通过，vue-tsc、ESLint、Prettier检查通过。首次类型检查发现动态base路径不符合生成ApiUrl类型，改为完整契约模板后通过，失败日志保留。真实浏览器DOM/截图与API、只读连接历史及配置证据在忽略目录`r02-c-console-presence-20261021-01/`，未重跑固件或Java门禁，文档门禁按无Java变更使用skip-maven。未提交、未推送。发生通知路线的Console缺口关闭；跨重启/长期稳定及独立恢复仍不由本片继承。下一片可按原R03/R04/R05计划分别核电池/低电来源、剩余控制命令与失联告警策略，不能把本片的连接判定解释当作全部报警完成。

## 状态维护与收口

后续在本文件更新差异行、DEV-Rxx、TEST-Rxx的状态和证据入口；原JG_M01保留原工程清单、历史T00～T11及候选实测记录，历史回执不重写。新增物模型key/命令语义仍须同步代码、不可变版本、测试和平台绑定；未核定的候选key不能先发布为已支持能力。

本次迁移完成的是文档归档与任务规划，R01～R06的开发/测试没有因此转为已完成。验收时须逐项给出“通过／失败／待人工／缺资料／不适用”和证据；完整功能父项须等待所有纳入范围的子项完成或明确裁决，不能提前关闭。

## 2026-10-16 自主软件推进记录

本轮按“先自动、后人工”完成了可离线执行的PC侧UART诊断开发与宿主回归，没有改AT32固件、连接J-Link、派发锁控命令或启动本机服务。新增UART离线诊断器（`jagonzn-device-sdk/at32/tools/native_uart_diagnostic.py`）：输入上限64KB、输出观察上限64条；只输出帧方向/命令/长度/校验、采集窗口时间及心跳Path/Sta/BLE原始状态，不保存任意帧负载，不把Sta2映射成防拆事件。采集时间戳明确表示整段抓取窗口，不伪装为逐帧锁控时间。

回归记录位于忽略目录`.private/at32-validation/capability-gap-autonomous-20261016-01/`。新增诊断器测试8项及命令行入口3项边界检查、现有UART业务解析11项、命令入口7项、PC恢复/置备/守护44项、容量/包/更新检查23项，以及旧协议来源交叉检查均通过；UART控制器状态向量程序也通过。随后对全部AT32离线Python `test_*.py`执行发现式回归，共116项通过，日志为`at32-unittest-discovery.log`。另运行平台宿主定向回归52项：命令派发21、事件入站22、属性入站3、命令请求解析1、MQTT入站3、Kafka交接2，日志为`platform-uplink-command-tests.log`；使用mock/内存依赖，不启动API、Broker listener或设备命令消费者。只读复核旧参考工程发现：0x8500关锁分支经`LOCK_Control(PATH_NET, LOCK_OFF)`构造UART02 `[1,0]`，但旧发送函数的RT_OK由ACK标记产生，不含独立锁舌位置证据；0x840D查询路径直接把`Battery`置0，不能作为电量采样。来源文件摘要与判读记录在忽略目录`legacy-reference-audit.json`。这些是代码静态证据，不证明新板控制器的现行协议或物理动作。全仓文档门禁（本地链接、23项Markdown链接回归、Java文档一致性）与23模块Maven reactor测试均通过。离线用例使用合成输入或内存目标，不构成实物、当前平台或固件构建资格。只读检查发现Docker依赖容器健康，但本机API端口8080/8081和Console端口3007没有监听；本轮未启动服务，也未访问设备。

当前接续：10月19日已取得两轮本板Path8释放/拆壳语音关联，详细回执见上方“外壳检测开关对照”。R02发生通知来源、Sta1/Sta2去重、无效时间隔离、耐久重放及新模型/规则宿主切片已完成；容量切片已通过，当前继续处理旧来源模型迁移，完整候选统一审查前不烧录。持续防拆状态、恢复码及0C仍需补证，电池/供电通道、主动关锁TX/RX及声音命令的人工测量/观察在TEST-R03/R04；本机平台/API恢复和当前设备重新置备在TEST-R05。全程未提交、未推送。



**R02-C阶段A实板安装（2026-10-20，通过写入及读回，尚未联网验收）。** 负责人报告板背3V3为3.364V、J2 VTref为3.746V后明确授权“直接烧录”。仅本次测试板调用显式参考电压例外，绑定候选应用摘要和实测值，默认2.8～3.6V门限保持不变；实际探针参考值3.738V，不据此认定电气差异已修复。探针4025066983、原应用/Boot及来源身份摘要均核对一致，重新读取一致双备份后写入0x08002000起118784字节。应用SHA256为`d460365359f9b5febaa5c9cafd3d9661b127ddd911bf028114b91fdb612fc700`；整片及随后两份新鲜读回均为`b229a2e7f308d4775eaadba7fb1ca6779d97e90338491473e88cc12c986b135e`，Boot11、末尾4KB及旧来源保留。

最初RAM未就绪，设备名读取失败，改用Flash中来源身份摘要交叉核对后才执行写入。写后整片验证通过，但CPU文本状态检查失败；后续调试寄存器确认未暂停，故未重复烧录，而重新冻结暂停期间IWDG、暂停CPU并读取DHCSR=196611确认S_HALT，最终双备份再次匹配。工具补齐写后再次暂停、保留调试冻结及状态检查，定向25项测试通过；参考电压例外5项及此前完整171项回归通过。未认定CPU运行变化的具体根因。回执在忽略目录`r02-c-install-02/installation-receipt.json`，原失败和执行回执保留；当前CPU暂停，没有显式复位、开锁、来源迁移或平台换绑，未提交推送。下一片按阶段B以安装后新鲜双备份生成来源迁移审查，完成精确模型发布/绑定协调后再受控启动，验证真实MQTT收包、属性历史、影子及防拆事件/告警；R02-C和DEV-R02父项继续开放。


**R02-C阶段B：真实来源迁移、模型切换及上报实板闭环（2026-10-20，通过本片范围）。** 负责人批准对应单页迁移与后续受控验证后，执行计划规范SHA256=`f6d1c2e61571e492863aa206c0776a037d9f9a859d8568c259c545d8d884a80e`：新鲜已安装双备份再核一致，仅写0x0801F000非活动来源页1024字节，v3代际179转为v5代际180；整片SHA256=`89dc6a0a4a0241ee339f0737583f1d9b1b87ca6f2e7f64d37e9edb819b87adcd`逐字节通过，CPU暂停。Boot11、应用及其他业务页保留，3条旧来源的ID、原始时间、正文摘要和1.0.0归属保持，不确认或删除。

正常API发布的真实1.1.0模型UUID=`01a1583f-f198-713c-a77c-7e4bf71b252e`，服务端快照摘要`38ee6e40202a363febdfd891d7942ca0aeae3e0fcde429668bab086140650ef1`；完整快照保留原6属性/4事件/15指令，加入防拆属性与事件为7/5/15。稳定transitionKey完成绑定升级，生效时间2026-10-20T07:43:08.585743Z；显式复位后按1.1.0、18444资格置备，使用新时钟和熵、ready最后设置。OPEN关闭，未派发机械指令。当前设备ONLINE、IP192.168.1.61，运行只读核对phase4/error0，671651毫秒时CPU运行、资格18444；v5来源页保留上述3条原件。已同步本机身份及资格材料，并保存旧文件副本。

本机TLS采集最初错误沿用旧允许来源192.168.1.139，同端口已有指定192.168.1.61的旧台架入口，未取得报文；核清两个进程后以实际DHCP地址替换入口，设备自主重连，未再次复位。首轮真实24次MQTT收包/13个唯一消息核对四项心跳online、doorOpen、unlockCount、bleConnected，逐项匹配1.1.0属性历史的原时间/值和当前影子；重复门态原消息未重复建历史。不能将缺少电池字段解释为电池功能已通过。

发现并修复平台规则缺口：创建新增tamperNotice规则两次明确返回400/40004；AlarmRuleService调用原类型属性表校验，无法识别绑定升级才新增的属性。新增设备域当前冻结版本校验端口并切换规则校验调用，保留租户/项目归属、上报方向、数值/量程校验，校验期间若版本切换为HISTORY_ONLY则拒绝；没有修改原类型表或冻结模型。设备域7项与告警3项定向测试通过；增加完整HTTP回归，证明原类型仅online而当前绑定拥有tamperNotice时可建规则，阈值越界仍拒绝。首次HTTP环境启动因Windows Unix socket临时目录导致Redis初始化失败，指定既有短socket目录后重跑通过；失败日志保留，不计为业务通过。首次打包因运行中的JAR占用无法重命名，停止已核定本机服务后重新打包通过并用原配置启动；文档门禁首次也因同一运行JAR阻止clean失败，将已验证服务包移到忽略目录运行后，完整文档门禁含Java一致性检查通过。未改公网。修复后真实公开API创建并启用防拆规则`01a15852-b129-7bec-a49e-9dcc637eb202`，无通知绑定、无App设备受众，Webhook边界关闭。

第一次人工按住/松开有语音，但锁控UTC仍为2023年，原来源保持隔离，未补造时间。随后setLockTime、readFirmwareVersion、readDoorState三条正常平台命令均SUCCEEDED；没有开锁命令。第二次人工按住10秒后松开有语音，产生新来源`01a15856-948f-72ef-95be-cc6c6c5055b6`，发生时间2026-10-20T08:03:51Z。捕获tamperNotice=1属性及Path8/Sta1防拆事件，按精确消息ID、完整属性时间窗口、模型UUID及CURRENT资格核对平台事实；影子tamperNotice=1，对应告警`01a15856-959c-7ccf-887c-229c17898c4b`为ACTIVE，至少6次属性/事件收包重放仅生成1个事故。未确认或删除任何来源、未自动清警，没有把发生通知解释为持续外壳状态或独立恢复码。

最终服务包SHA256为`216761ddad28f5d74da29e4b4fcf7ff4becee88ba04492c6a5f2565919ca53c4`，从独立忽略目录运行，已核1.1.0绑定、ONLINE、原ACTIVE告警唯一性、精确防拆来源入库证明；同规则不变语义更新成功，阈值2仍被400/40004拒绝。新增绑定切换竞争反例后的定向10项测试再次通过，完整HTTP1项及全仓文档门禁（含23模块Java检查）、最终链接与空白检查通过。所有来源确认次数为0。

证据在忽略目录`r02-c-live-migration-01/`及`r02-c-live-switch-01/`：迁移执行回执、模型发布/绑定、启动、实际MQTT、属性历史/影子、来源原件保持、授时/查询和tamper-platform-verification均已保存。本片完成迁移和模型衔接、四项心跳及一次真实防拆发生闭环；下一片为告警人工确认/清除/再次发生及离线防拆重放，Console可视与栈峰值等仍未验收，R02-C/DEV-R02父任务保持开放。未提交、未推送。

### R03 现场供电确认（2026-10-19）

现场确认新板仍由原12V适配器供电，未安装电池，板上Type-C未接电脑。本轮先覆盖无电池、外接DC场景；电池电压、SOC、低电与充电状态仍未验收，不能用外接供电或固定值代替。现场万用表DC电压对照：板背3V3对GND为3.364V，12V测试点对GND为12.108V（用户现场读数，非固件遥测）；5V测试点为0.0011V；固定同一GND后复测3V3仍为3.364V、5V仍为0.0011V。5V点所属电源网络及使能条件尚未确认，不能仅凭标注和近零读数判定故障，也未认定为USB VBUS。尚未执行供电切换。这些静态读数不构成纹波、负载稳定性、电池采样或充电功能验收。

参考工程 `UserSys.c` 的 `SYS_Get_Bat_Power` 使用PA5/ADC5候选，定义R1=100、R2=22及整数表达式Rs=(R1+R2)/R2，再以Vale*33*Rs/4096换算并限幅320至420。该表达式的整数截断、输出量纲和限幅需要重新审计，不能直接移植或据此确认本板实际分压与电池体系；当前应用19不初始化该采样通道。本轮没有改动固件、烧录或提交推送。


### R04 软件侧只读预检（2026-10-19）

现场确认只有J-Link和万用表，没有独立USB转串口或波形采集工具；板上Type-C的串口能力未确认，外部TX/RX波形取证暂未执行。保持原12V供电，本轮没有连接Type-C或修改接线。

使用现有只读采集器对精确应用19执行10秒预检，回执位于忽略目录`.private/at32-validation/replacement-board-platform-13-02/application19-capability-audit-20261019-r04-preflight-01/uart-receipt.json`：完成10.158秒，收到10个01/01/22普通心跳，全部Path0/Sta0；CPU运行，phase=1、error=0、qualification=0，处于等待置备阶段，未执行平台关锁。整片Flash前后摘要一致，无目标写入、复位或设备命令。该短窗口不证明长期稳定性。

源码`jagonzn_board_port.c`的`send_byte`等待USART_FLAG_TDE后写DT，`tl_port_lock_write`写完全部字节即返回，没有等待最后一字节发送完成标志。因此发送函数成功仅支持软件已逐字节提交数据，不能证明最后一字节已离开引脚或锁控端接收；此限制不是关锁故障根因结论。后续需恢复本机测试平台及受控置备后才能采集一次命令关联状态，外部波形证据仍待工具；不沿用旧命令或自动回锁判主动关锁通过。未烧录、未提交、未推送。


### R05 本机连接恢复与重启线索（2026-10-19）

本机API8080健康检查UP，原DPAPI测试会话可正常读取目标设备与最近50条命令，设备OFFLINE、无未决命令；本机192.168.1.99，回环Broker1883可连接。现有台架证书有效至2026-10-22T03:56:44Z。恢复限定单一来源192.168.1.139的TLS18883入口后，对精确应用19完成一次RAM置备，资格2060保持OPEN关闭，无显式复位或烧录；配置写后核验通过，最大时钟误差约183.3ms。置备前整片双备份一致、来源9条。

设备停留phase3/error0，65秒内未ONLINE；入口观测到192.168.1.61连接，但未完成板内IP关联，不把它记为已确认设备地址，也未放宽来源。随后只读核对板内IP得到0.0.0.0；进一步读取发现phase1/qualification0，运行计时从约542秒降至54秒，RAM配置已清空。用户确认期间没有动设备。本轮没有执行reset命令；此为观察间发生重新启动的证据，不足以定位供电、复位线路、调试连接或软件根因。

只读复位线索读取：previousBoot的16字全零；retainedTrace启动计数1、IWDG标记0、原始CTRLSTS=201326592（0x0C000000），boardTrace四字全零；同一会话millis122681至125805正常递增。未据此断言具体根因。恢复及失败回执分别在忽略目录`replacement-board-platform-13-02/application19-network-restore-20261019-01`、`application19-network-rebind-20261019-01`、`application19-network-ip-check-20261019-01`及`application19-network-reset-trace-20261019-01`。本轮未派发查询或机械命令，未确认/删除来源，重启后未自动再次置备。原限定来源TLS入口仍保留用于台架诊断，不代表设备已上线；下一步先诊断无人工操作的重新启动及当前来源身份，再恢复命令测试。


### R05 J-Link会话与复位来源对照（2026-10-19）

三轮只读连接对照已完成：各轮保持5秒、退出后间隔5秒再连接，millis依次259168→264278、271417→276526、283679→288785，轮内与跨轮均递增；phase1/error0/qualification0，三次closeErrors均为空，无目标写入、命令或显式复位。本次短窗口未复现会话切换触发的重新启动，不能据此关闭间歇性重启债务。回执为忽略目录`replacement-board-platform-13-02/application19-probe-continuity-20261019-01/receipt.json`。

源码与候选布局复核：应用19的RW_TRACE位于0x20007FC0，标为UNINIT；Boot11的RW_BOOT上限0x20007FC0，已用0x3B68，未覆盖尾部64字节，因此当前链接布局不支持“常规零初始化必然清空该区”的解释。参考驱动以标志低5位选择CTRLSTS位；0x0C000000对应PINRST与PORST，未包含SWRST/IWDGRST。这支持进一步检查复位/供电路径，仍不能仅凭一次启动标志确定电源瞬降、外部复位、调试器影响或故障部件；未取得波形。previousBoot全零与启动计数1保留为观察，不据此认定某个根因或修复。未改固件、未置备、未烧录、未提交推送。


### R02 防拆发生通知软件切片（2026-10-19）

本轮仅修改源码、模型候选与宿主测试，不连接探针、不操作实物、不发布或绑定模型、不启用平台规则、不提交推送。已安装实物仍为应用19，不能继承本轮候选的软件能力。用户要求异常重启定位暂缓，该债务保持未解决。

**发生合同与实现。** 新增显式资格`TL_CTL_TAMPER_NOTICE`（位14），默认不启用；仅本板已取得证据的Path8/Sta1形成发生通知，Path8/Sta2可解析但不生成另一来源，其他Path的Sta2仍拒绝。持久来源使用专用flags位16而非伪造旧记录类型；来源、三个预留messageId和原始UTC先存储，再重建`tamperNotice=1`属性及`event/tamperNotice`事件，事件携带sourceRecordId、rawPath=8、rawState=1、unlockCount，不携带密码、卡号或推断门态。该转换不更新门磁/开锁计数基线，也不触发机械命令。

相同UTC/计数的重复Sta1由持久签名及队列原文去重，Sta2不另生成来源；跨重启和已确认来源后仍保留最新签名。可信时间更早或同秒不同计数返回冲突，不静默认作重复。后续不同可信时间的Sta1只能说明再次通知，不能证明独立新事故；平台活动代保持同一告警。原UTC为0或2023等不可信日期时耐久保留但禁止转换上报，不用PC接收时间补造。普通Path0/Sta0不复位防拆去重状态，也不发送tamperNotice=0、持续tamperActive或恢复事件；停响、合壳及平台清除仍分开验收。

**格式与升级边界。** 未记录防拆前仍写v3页，保留旧格式及未用字节；首次成功提交防拆来源后写v4页，页尾976～987保存签名。新代码读取v3/v4，旧固件不兼容v4，禁止直接回退；源条目仍96字节、容量仍9条，满队列明确背压，不驱逐旧来源。原PC人工OPEN对账工具仍仅接收v3，未扩展为v4维护资格。旧非空队列与模型版本冲突仍拒绝，本轮没有迁移或删除实板9条旧来源；新旧来源模型共存/迁移方案须先审查，不能把旧记录改成新模型伪装原上报。

**模型与规则候选。** 新增`jagonzn-device-sdk/at32/models/jg_m01_tamper_notice.json`，完整保留旧6属性/4事件并扩为7属性/5事件；旧已发布模型文件不改。宿主使用1.3.0作为新冻结版本场景，不代表实际已发布版本号。新增告警模板（`jagonzn-device-sdk/at32/models/jg_m01_tamper_alarm.template.json`），绑定专用tamperNotice、EQ1/零延迟激活，EQ0作为尚未由固件产生的恢复输入；deviceId为空、enabled=false，必须填入明确测试设备并经正常API校验后才可启用。模板不是可直接发布的有效请求；不因模板存在而声称完成规则上线。现有平台不需修改生产实现；新增设备事件冻结模型边界与告警状态机宿主用例。PC来源证明工具支持新事件key，仍要求精确messageId、来源正文、时间、CURRENT绑定及模型ID全部匹配，不能凭PUBACK释放来源。

**验证。** `tamper-notice-host-20261019-04/host-receipt.json`通过当前C源码的完整Windows/WSL宿主回归，含ASan/UBSan、TLS/MQTT、18项上行、12项UART、命令/门磁及运行层向量；防拆向量覆盖显式资格、Sta2、重复/同秒冲突、未知门态、原ID/时间重放、跨重启/确认后签名、UTC0/2023隔离、无自动恢复、满9条背压及1025个单字节写入中断位置。模拟中断不是实板断电测试。`tamper-old-v3-compat-20261019.json`用新C转换器只读复核此前实板v3备份，9条来源的完整清单/原messageId/正文与原结果一致；没有访问实物。`tamper-python-20261019-04.log`：126项通过，含新增精确防拆事件业务证明反例。`tamper-platform-host-20261019-02.log`：设备事件校验60项、告警状态机3项及规则动作5项通过，使用mock/内存依赖，不代表实际MQTT入库、PG事务或Console验收；所选EventIngestionServiceTests不在本次reactor模块中，未运行，不计入数量。

**资源门槛未通过。** 已用本机Keil ARMCC5.06u6 build750、Boot11共享ABI、门磁关门电平1、锁定BearSSL进行完整编译。最初链接不能放入的段合计0x220字节；合并JSON编码、CRC和耐久计数分支后仍未通过64KB硬限额，当前O3结果见`tamper-notice-arm-budget-20261019-09/link.log`（L6407E未分配段合计0x58），O2/O1等功能比较也未通过。该数字是链接器未分配段大小，不当作精确最终ROM或超限字节统计。所有失败构建保留日志，没有放宽应用区、删除安全校验、缩栈或产生可烧录包；静态RAM与栈峰值不能据失败链接认领通过。

全仓文档门禁通过（935份Markdown链接、23项链接回归、迁移指纹、Java文档一致性及23模块Maven reactor编译/文档检查）；日志`tamper-docs-gate-20261019.log`，不将文档检查当作平台全量业务测试。

剩余：完整升级包、栈峰值与实物资源验收（本次64KB链接门槛已通过）；v3旧来源与新模型迁移和v4维护/回退方案；实际新模型发布绑定、规则启用、属性/事件入库、Console读取；最终统一候选审查后再做实物发生、重复、断网重放及人工确认/清除/再通知。持续外壳状态与自动清警因缺恢复协议继续不实现。全部回执位于忽略目录`.private/at32-validation/`，失败回归与修正后通过日志均保留。


### R02 64KB容量切片（2026-10-19）

容量门槛已通过，但不代表完整固件获准烧录。仅在忽略目录离线构建、诊断和测试，没有连接J-Link、操作锁具、改物理分区、缩减8KB栈、确认/清除来源、发布模型或提交推送；原R02阶段的容量失败日志保留为历史。本轮下一项仍是旧来源模型迁移与v4维护/回退方案。

诊断仅使用不可烧录测量链接图核对实际体积，初始ROM66064/RAM32168；先前L6407E所报0x58是未分配段大小，不是超限总量。单元O1/O2矩阵测量没有改变依赖源码或算法。合并防拆与原记录的消息编码，内部UUID缓存改为16字节并在输出时恢复同一规范文本；冲突检查合并到公共函数，仍核UUIDv7、来源ID/消息ID重复及失败原子性。持久页元数据的RAM字段顺序与原页对齐，批量复制替代逐字段/逐条循环；通过字段偏移约束，页布局、CRC、提交标记、旧来源原文均不改变。

通用转换器默认保留8来源缓存；Boot绑定固件每次只从一个耐久来源重建临时转换器，显式使用`TL_LOCK_SOURCE_LIMIT=1`。这仅缩小单次转换的临时缓存，持久队列仍9条、每来源3个消息ID、批次最多3消息；不驱逐来源或减少防重复检查。单来源模式下全局缓存为本地来源的子集，保留本地ID冲突检查；宿主分别验证通用模式和固件模式，并逐项比较同一持久清单。

构建器允许显式`--multifile`与精确Boot绑定组合，仍拒绝与布局外诊断/组件保留混用；组合编译新增同一板型、共享ABI及临时缓存宏，回执记录完整defines。`--compact-code`固定七个锁定BearSSL单元的测量配方：原握手/P256/i31解码/PRF为O2，AES CT及i31乘加为O1，多散列为O2，其余O3。未换算法、未关闭证书/时间/随机源/消息校验。上述是编译体积资格，不能替代ARM实板时序和网络重连复验。

**制品与复现。** `tamper-capacity-20261019-09/`及`tamper-capacity-20261019-10/`两次全量构建的BIN逐字节一致，后者补全配方/defines回执：Boot11共享ABI精确匹配，门磁关门电平1，AXF/HEX/BIN一致；应用65532/65536字节（余4），静态RAM32160/32768（余608），仍包含8KB栈，峰值未测。BIN SHA256=`b28fa0fd4f48748cce381c8dab54dcb998c9a0734a4d7668625458e9c24a1a84`。当前只有容量开发候选，没有生成可获准执行的整机升级计划；后续功能或迁移代码增加时必须重新过容量门槛，4字节不能解释成有功能扩展余量。

**验证回执。** `tamper-capacity-host-20261019-02/host-receipt.json`为最终C源码的完整ASan/UBSan宿主回归，通用19项上行与12项UART、原TLS/MQTT/命令/门磁/身份/日志/运行层向量通过；新增单来源临时转换配置再次运行完整运行层向量（含防拆1025个写入中断位置、命令2050及确认3075个中断位置），清单与通用模式一致。新旧两配置读取此前实板v3备份的9条来源，消息ID和正文保持与原清单一致。Python发现式回归127项通过，含新增构建配方边界，日志`tamper-capacity-python-20261019-02.log`。本轮未改Java，沿用上一软件切片相同Java源码的68项定向宿主测试及全Maven文档检查；没有重复认领平台实物或PG资格。汇总为`tamper-capacity-result-20261019.json`，全部位于`.private/at32-validation/`忽略目录。


### R05 断网告警规则及恢复闭环（2026-10-21）

**缺口与实现。** 原告警规则只有设备数值属性入口，连接事实虽能将设备标OFFLINE，却没有进入告警状态机。新增设备域原事务连接边沿事件，告警模块监听MQTT的CONNECTED/DISCONNECTED；设备锁、有效会话账本及项目生命周期校验沿用原路径。公开Webhook关闭时内部告警仍执行；管理停用/归档清理不冒充物理断网。保留规则键`platformConnectionOnline`只接受平台事实（离线0、在线1），设备遥测即使出现同名属性也不能影响此告警，不向影子、属性历史注入伪造设备值。

当前限定规则为EQ0立即触发、EQ1立即恢复、持续秒数均0；不支持的阈值/持续时长直接拒绝，不假装已有延迟定时器。这里“立即”从平台确认连接边沿算起，不能消除前片记录的Broker/台架连接判离线窗口。创建规则不回填历史断连，后续真实边沿才生成事故。已有事故的ACK维度在自动恢复时保留；新的离线事故使用新实例。模板位于`jagonzn-device-sdk/at32/models/jg_m01_connection_alarm.template.json`，默认停用且deviceId为空，Console提供“使用设备离线条件”快捷配置与等待超时说明。

**软件验证。** 真实HTTP/PG/Redis/RLS/MQTT连接账本5项旅程通过：最后一个有效会话断开才激活、重连自动恢复并保留ACK、重复和旧会话回调不重复激活、再次断开新建事故、回滚同时撤销连接和告警、设备伪造值不评估、归档项目只清理连接、非法条件及外设备拒绝、VIEWER禁止管理。原MQTT边沿9项通过；收尾保持原非法遥测的失败指标，补回归后告警状态提示/指标4项通过，合计18项相关测试。首次新测试错误使用data包装读取创建响应，修正为现有原始响应后5项通过，失败日志保留。Console类型检查、聚焦ESLint和格式检查通过；首次ESLint从根执行未指定配置的失败保留为命令调用问题，后续显式使用既有mjs配置通过。

**本机实物准备与待验。** 已复制加载本机后端候选SHA256=`51e3cc11633be936a6915de48a33140ea1c65043002745df206442ac104f0d7f`，未部署公网。现场确认温度正常、供电稳定且空闲；只读发现原固件运行于phase1、RAM身份与资格未就绪，按既定流程恢复身份/18444资格/新鲜UTC与熵，无复位、无PC Flash写入、无开锁命令。一次整片只读失败停止并保留，随后小范围和整片诊断通过再恢复。恢复后ONLINE；Boot、应用、缓存/元数据前124KB保持一致，来源两页0x0801F000/0x0801F400由设备运行写入，不能把整片不同误写为烧录变化。规则通过公开API创建并启用，ID=`01a15bf1-0799-7e9a-905f-c4fc7a211422`，无通知绑定、无App受众、公开Webhook关闭。用户只拔RJ45并保留供电后，2026-10-21T00:53:22.143209Z连接账本记录keepalive_timeout，00:53:22.146028Z同事务产生ACTIVE事故`01a15bf2-d065-7726-9a97-ec992925e667`；接回RJ45后00:54:54.081903Z自主重连，00:54:54.084669Z同一事故CLEARED/AUTO_RECOVERY。不可变事件恰为PENDING/ACTIVATED/CLEARED各1条，触发和恢复各自保留平台来源消息ID；无重复事故、无人工清除、无复位/重置身份。影子没有注入platformConnectionOnline，设备最终ONLINE。以上是平台确认连接后的事务记录，不把人工拔线时间或API轮询时点当成精确断网时刻，也不将本轮keepalive_timeout替换成前片的tcp_closed。

收尾保持原非法遥测的失败指标，新增回归通过后重新打包加载本机最终候选SHA256=`666ef3c1baaf84f2cd086f8018de197fcbe778142dec3c4ce76c206634805f4f`；实物拔线证据对应前述51e3候选，连接告警逻辑未再改动，最终候选只作现存ONLINE/规则/已恢复事故的API复核，不认领第二轮实物拔线。证据统一在忽略目录`r05-connection-alarm-01/`，本片不改AT32固件、不提交、不推送。18项相关测试、Console类型/静态/格式、完整文档及23模块Java文档一致性检查通过，git diff --check通过。本片MQTT断网告警及自动恢复闭环已完成；冷启动自主恢复、异常重启根因和长期稳定性仍开放，不由这次PC辅助置备继承通过。


### R03-A1 电量、低电来源与平台映射核对（2026-10-21）

**结论。** 本片完成来源核对，R03整项未完成。负责人再次确认当前只接原12V适配器、未安装电池；已有3V3/12V仪表值是供电轨读数，不能转换成电池电压、SOC或低电。当前固件没有可信电池采样，绑定模型1.1.0、reported影子和设备规则中均无电池/低电字段。实际最近8条周期MQTT报文均只有online、doorOpen、unlockCount、bleConnected；未观察到电量字段。这里的缺失是尚未实现和取得来源，不是“电量正常”或“低电告警已经通过”。

**原工程定位及实际复算。** 参考根为`D:/MQTT/project/AT32415_ZN_DM08_PRO/AT32415_ZN_DM08_PRO`，保持只读。

| 来源 | 代码事实 | 当前判定 |
| --- | --- | --- |
| `UserApp/IOConfig.c:22-24`、`IOConfig.h:32,46-47` | PA5/ADC通道5，注释分压上100k/下22k；USB候选PF6、DC候选PF7且注释低有效 | 只是参考工程定义，不证明新板焊接网络或电池插座归属；USB/DC检测宏只有定义，未找到业务调用 |
| `UserApp/UserSys.c:529-568` | R1=100、R2=22、Rs整数除法为5；`(Vale * 33 * Rs) / 4096`后钳到320～420 | 提取原C函数与SOC函数，仅用ADC入口桩替代硬件/滤波，GCC/UBSan遍历0～4095全部4096个输入：公式最大164，返回值全部320，SOC全部0；不能直接移植 |
| `UserApp/UserSys.h:238` | SysVar.BAT为uint8_t，但上述函数向其写入320～420的0.01V数值 | 本次恒320写入后实际变64，存在独立的存储截断问题；电压与百分比需分类型，不能复用BAT字节 |
| `SYS_Get_Bat_Power`全参考C/H搜索 | 仅找到函数定义，未找到调用或声明 | 即使修改算式，仍未形成采样→运行循环→上报链路；Hardware.c的ADC初始化不等于已采到该电池 |
| `UserApp/NetAPP.c:473-481` | 0200扩展E3六字节固定00 64/01 A4/02 58，即100、420、600 | 百分比/电池电压/充电电压都是写死占位，不作为平台迁移来源 |
| `UserApp/NetAPP.c:1275-1289` | 840D查询把Net_UP.Battery置0 | 不是实测0%，不能补成成功的电量查询命令 |
| `UserApp/UserSys.c:519-523` | CHARGE/UNCHARGE均为空分支 | 无充电开始/结束来源；外接适配器供电不等于充电 |
| 当前UART01/22字节 | 已有解析结构含计数、UTC、BLE、Path/Sta、密码编号、卡号、MAC、版本，没有电池字段 | 本次没有确认新的低电UART命令或Path，不能将防拆、门磁或某个保留字节冒充低电 |

**平台映射方案（待来源成立后实施，尚未发布）。** 下列名称是后续版本的候选合同，不表示当前设备已经支持，也不在当前模型补空值/0值。

| 能力 | 候选字段及含义 | 实施前置与验收 |
| --- | --- | --- |
| 电池电压 | `batteryVoltage`，NUMBER，单位V；带真实采集时间 | 先确定电池端到PA5的网络及实物分压、参考电压和标定；无电池/采样无效时省略。原始ADC及标定参数保留用于仪表对照 |
| 电池百分比 | `batteryPercent`，NUMBER，整数0～100 | 电池化学体系、串数和有效曲线确认后才换算；电压不能直接命名成百分比 |
| 低电/恢复 | 首先采用已标定电压的显式低阈值与高恢复阈值规则；若取得独立锁控低电字段，再单独定义`lowBattery` | 阈值由真实电池规格和负载条件确定，不预设20%或3.2V；验证正常→低电→恢复、ACK保持、重复/离线重放。无电池不能产生“低电”或“正常恢复” |
| 供电来源 | `powerSource`，有明确来源后才定义DC/USB/BATTERY等枚举 | PF6/PF7仅候选；单一DC现场读数不证明全部供电切换，未知时省略 |
| 充电状态 | `charging`，SWITCH，必须来自充电芯片/明确协议 | USB插入、适配器供电或5V测试点均不能替代充电状态；充电电压也不是充电状态 |

| 切片 | 状态 | 下一步及交付 |
| --- | --- | --- |
| ~~R03-A1 来源与平台核对~~ | 已完成本片限定核对 | 上述源文件摘要、4096点原C复算、模型/影子/规则及8条实际MQTT清单可追溯；不是低电功能通过 |
| R03-A2 电池网络确认 | 待板级资料/实物输入 | 明确哪块板/哪个插座接哪种电池；确认PA5网络、实际分压、DC/USB检测网络。缺原理图时由有经验人员做断电走线/通断确认；不要求在带电芯片细脚上试探 |
| R03-A3 电压采样实现及标定 | 等A2 | 新固件显式配置正确通道，补超时/滤波/有效性/合理范围；正常电池与仪表多点对照。没有电池识别来源时不将悬空ADC视为电池 |
| R03-B1 模型和低电闭环 | 等A3及电池规格/可控测试条件 | 发布独立新模型并走既有绑定/来源审查；核MQTT→属性历史→影子及告警触发/恢复，不能沿用固定E3或840D值 |
| R03-B2 SOC、供电与充电扩展 | 分别等待曲线/检测来源 | 每项独立验收；不因电压成功自动认领SOC或充电能力 |

证据在忽略目录`r03-battery-source-01/`：source-audit.json及提取C函数/编译日志、platform-audit.json、mqtt-audit.json。只读候选校验后尝试观察RCC/GPIO配置，但既有native_probe地址白名单拒绝外设寄存器，已停止，未扩展保护、未启用ADC；该检查记为未完成，不据此声称测到了PA5电压或实际检测电平。首次离线复算因WSL输出编码导致脚本失败，显式解码后完成；平台脚本的deviceTypeId字段假设修正为既有typeId后正常读取。这些调试失败不作为硬件故障结论。

本片仅源码审计、离线原C复算、设备候选只读校验和平台/MQTT只读核对；未修改固件或平台模型/规则，未烧录、未复位、未派发锁控命令、未提交、未推送。下一片为R03-A2，当前阻塞是电池网络/分压及真实电池参数，不是继续采集没有电池字段的心跳即可解决。


### R02 防拆周期语音与当前显示复核（2026-10-21）

负责人反馈外壳持续拆开、数分钟重复语音，但四键周期属性和告警列表未见防拆。本次只读核实：周期快照的确只有online/doorOpen/unlockCount/bleConnected，tamperNotice通过独立property/report及event/tamperNotice消息上报，不属于四键周期快照，也不是持续外壳状态。当前影子tamperNotice=1、规则01a15852-b129-7bec-a49e-9dcc637eb202启用；事故01a1586e-dd1f-7da4-8de3-7b1356fa3613仍ACTIVE/UNACKNOWLEDGED，Console当前项目/设备告警页真实DOM可见LockTamperNotice，激活时间2026-10-20 16:30:22。5秒刷新是列表读取频率，不是告警生成频率；已有ACTIVE事故不能按每次旧来源重发重复建单。

同时发现真实显示缺陷：DeviceCapabilityContent每5秒后台读取前清空rows并置loaded=false，列表会短暂消失。已改为同设备后台刷新保留已读记录及最近读取时点、不覆盖全屏加载遮罩；首次加载、翻页及切换设备仍清空，失败仍明确显示错误，不伪装新鲜结果。新增等待中的后台刷新/切换设备隔离用例，相关3文件15项通过，类型/ESLint/Prettier通过。首次从根直接调用vitest触发auto-import模块解析错误，改用pnpm --dir既有工程入口后通过，未修改依赖或构建配置。

本次不能将“最近收到防拆MQTT”当作新播报已采集：截取的最近消息为10月20日16:21:20/16:28:34原发生、原消息ID重发；来源页generation192、队列已满9/9，仅其中两条可转换来源为防拆。未确认/删除业务来源。12秒被动UART观察帧数2423→2435、无损坏，均Path0/Sta0；锁控UTC为1703728287→1703728299（2023年），未覆盖负责人这次语音播报瞬间。队列满会拒绝新来源、无效时间会隔离；但尚不能据短窗认定本次每次周期语音一定产生了新的Path8/Sta1，也不能只用昨天ACTIVE事故证明今天的所有播报已上报。

本次修复仅Console显示。下一步先处理可信已落库来源的证明及积压确认、校时，再按一次明确的防拆发生窗口核新UART→来源→MQTT→历史/影子/告警；保留2023隔离来源，不以改发生时间或删除队列恢复表面通过。证据在忽略目录tamper-live-gap-01/（平台读取、原ID旧时间MQTT、12秒UART、前后Console截图、15项用例日志），来源页只读解析材料在r02-c-live-switch-01/tamper-live-gap-01.json。本轮无固件/模型/规则变更、无烧录/复位、无锁控动作、无来源确认，未提交、未推送。


### R02/R05 队列积压、锁控校时及新防拆复验（2026-10-21）

负责人要求优先处理上一片发现的9/9来源队列满及锁控2023时间。本片完成当前台架恢复和一次新的实物防拆上报，未改固件；长期自动业务回执和冷启动自主校时仍未完成，不能将PC辅助维护宣称为永久修复。

1. 新鲜128KB双备份一致，摘要`4e461b8362985a02847641ba1c3de95105a43c3d8d6498556d945b8a745c9a85`，当前候选匹配。逐条核3条可转换来源的精确消息ID、完整属性历史窗口/正文、事件来源ID、模型1.1.0及CURRENT资格；其余6条不可转换来源不释放。仅在固件批次空闲、代次匹配和邮箱新序号下执行PC来源确认，队列9→6，前124KB及末尾命令日志2KB保持一致。隔离原始时间/内容不改写。
2. 通过正常平台API仅派发一次setLockTime，终态SUCCEEDED。随后8秒心跳的锁控UTC持续增长，与本机UTC最大差1.61秒；这是真实UART复核，不只凭命令成功认定校时。未复位或重置设备身份，旧2023来源保持原样。校时后补入一条有效快照，复验前队列7/9。
3. 负责人按要求按住外壳检测开关约10秒后松开，回复“锁壳已拆开”；239次被动采样明确见Path0/Sta0→Path8/Sta1→Sta2，未见损坏帧。新来源`01a15c24-92e1-75b9-a2f4-37ee2814301f`发生时间为2026-10-21T01:47:42Z（北京时间09:47:42），属性和事件共享原发生时间，使用各自新消息ID，MQTT原文、属性已处理日志及完整历史、事件params/来源ID/模型CURRENT、reported影子全部匹配。
4. 活动告警仍为`01a1586e-dd1f-7da4-8de3-7b1356fa3613`，没有按重复语音或Sta2另建事故。version1→2，lastReceivedAt由2026-10-20T08:30:22.918Z更新为2026-10-21T01:47:43.389Z，activatedAt仍保留原事故起点；未人工清除或确认告警。Console告警表新增“最近通知时间”，真实浏览器显示09:47:43，避免把昨天激活时间误判为没有新通知。
5. 新快照与新防拆两条来源也经平台完整证明后按空闲邮箱确认，队列8→6；两阶段共释放5条已证实来源，6条隔离来源逐条原样保留，最终余3个空位。来源确认由固件维护提交页，不是PC烧录新应用；Boot、应用、缓存/元数据与命令日志均未变。

Console相关15项测试、类型/ESLint/Prettier检查通过；文档静态门禁及git diff --check通过。本片无Java或AT32源码修改，不重复继承固件构建/烧录或长期稳定资格。回执统一在忽略目录tamper-backlog-recovery-01/：新鲜双备份、3条初始证明与确认、授时/心跳、239次UART、复验前后来源、新通知完整平台证明、2条收尾证明与确认、界面截图及summary。对应C来源解码材料按唯一标签保存在r02-c-live-switch-01/，不覆盖历史证据。

**保留问题与后续顺序。** 当前固件不把MQTT PUBACK当作业务落库确认，仍采用既定PC完整证明后确认来源，因此停止PC维护、再有新的业务来源时仍可能重新积压；本次释放空间不等于已接通自动业务回执。后续应先完成可验证的自动业务确认/受控PC维护链路及冷启动后可靠校时，再继续其他工作包，不通过删除6条隔离来源扩容，也不将当前四字段心跳或持续语音冒充新的防拆状态。当前这次新通知已验证；持续外壳状态、合壳恢复及锁控重启后自主恢复仍开放。全程不提交、不推送。


### 计划口径纠正与消息日志定位（2026-10-21）

负责人指出按住外壳开关后条件状态未自动清除，要求将正确报警闭环与下行实物验收列为主线。已将R02父项显式改为未完成，并在文首增加P0恢复来源/持续状态/自动清警、取消报警停响、主动关锁及15命令逐条矩阵。此前“发生通知上平台”的已验事实保留，但不再代称完整防拆闭环；人工清除后的再次发生不能代替合壳恢复。该计划登记不表示本轮已执行新的锁控命令或恢复测试。

同轮现场页面反馈消息日志未见tamperNotice：读取当前设备消息日志的2026-10-21T01:47:42Z～01:47:43Z窗口，精确属性消息01a15c24-92e2-7a63-b057-c5958ba200c2为PROPERTY_REPORT、摘要{tamperNotice:1}；事件消息01a15c24-92e2-774d-9116-c8b3795532a3为EVENT、摘要包含sourceRecordId/rawPath/rawState/unlockCount。真实浏览器当前消息页也可见09:47:42两行，之后多条四字段周期快照排在上面。日志不是缺失，也不能因此说tamperNotice已变成持续状态；topic在这两条已归一化上行日志中为空，不补造原始Topic。

设备详情消息表补消息类型中文显示（属性/事件/命令/回复），项目消息筛选补EVENT选项，保留原载荷与空Topic事实，方便从周期快照区分防拆发生报文。热更新后重新打开消息页，又直接核见10:02:49的属性上报{tamperNotice:1}及相邻事件行，截图保存在closure-plan-correction-01/tamper-message-log.png；该次仅核日志显示，不冒充新的合壳恢复或全链路实物验收。本轮仅计划/Console展示与只读定位，不改模型、固件或业务状态，不提交、不推送。


### R02-D1完整UART原始帧对照（2026-10-21）

本轮先核对实板Flash确为`r02-c-candidate-15`及Boot11，再按该候选map中的`lock_head`、`lock_rx`读取运行中的接收环形缓冲；不经过业务解析器筛选，不写RAM/Flash、不复位、不下发锁控命令。负责人从松开状态配合按住并持续保持，再松开；按住确认后的观察超过一分钟。原始材料限制在忽略目录`.private/at32-validation/tamper-recovery-contract-01/`，包含采集脚本、逐样本时间/头尾/溢出指标、动作确认标记、原始字节和分析摘要。

本轮收尾前分析179个完整且校验通过的帧，全部为命令0x01、22字节心跳；状态177帧为Path0/Sta0，松开对照出现Path8/Sta1及Path8/Sta2各1帧。全窗口心跳负载仅UTC的字节4、5及Path/Sta字节9变化，未发现独立合壳字段或此前被解析器忽略的其他命令。硬件接收溢出计数均为0；最大样本起始间隔约0.187秒，39次头部变化的快照未直接提取、留待后续稳定快照续读。环形缓冲256字节可能整圈覆盖，溢出计数不能排除这种宿主采集丢失，因此本结果不能升级为协议绝对不存在恢复帧的证明。

**结论与下一片：** R02-D1仍未完成，现有普通心跳不能区分物理拆开与按住合壳，不能实现可靠的tamperActive=false或自动清警。本轮排查未找到可直接补入当前解析器的恢复命令；后续应先确定外壳开关在锁控板的实际输入、可查询状态合同或可供网口板读取的真实通道，再实施R02-D2持续状态模型/规则及TEST-R02-D。不得用通知后的超时、Sta2或语音停止清除事故。未修改当前1.1.0模型、告警条件或确认状态；未烧录、提交、推送。


本日按负责人要求针对K1按下再次独立监听：先核实实板候选并启动原始UART接收环采集，再通知按下，负责人回复“已按下”。收集97帧，全部为校验通过的0x01/22字节心跳，Path0/Sta0共97帧；完整心跳负载只见UTC字节4、5变化，没有其他字段变化或未知命令。回复确认后持续观察约53.9秒，包含52帧心跳。最大样本间隔约0.180秒，接收溢出计数0；20次头指针变化快照跳过后续读，不能凭此排除环形缓冲整圈覆盖。结果限定为“本次未观察到明确合壳报文”，不认定键盘板未识别K1，也不证明协议绝对不存在该能力。原始资料在忽略目录`tamper-k1-press-02/`；用户按下回复时间不是精确电气边沿。采集结束关闭探针，不写入、不复位、不发命令，不清除平台告警。

### R02-D1开关归属与恢复通道核查

2026-10-21负责人确认：此前所有按住/松开操作的外壳检测开关位于**密码键盘背面的板**。这是现场位置确认，不是已确定开关接入的芯片型号、GPIO编号或电平极性。网口原工程`D:/MQTT/project/AT32415_ZN_DM08_PRO/AT32415_ZN_DM08_PRO/AT32F4xx/1.ZN-DM08/1.ZN-DM08-IV/UserApp/IOConfig.c`只定义PB3门磁、PF6/PF7供电检测、PA5电池检测，以及PB4/PB5唤醒、PB6/PB7串口等，没有外壳检测输入定义；不能把PB3门磁复用为防拆，不能从网口侧读取尚未知晓的键盘板GPIO。

同目录`UART_Comm.h`的`host_heart_beat_t`只含开锁计数、UTC、蓝牙状态、Path/Sta、密码索引、卡号、MAC和版本；`UART_Comm.c`的心跳处理只有Sta1发生记录以及Sta0与门磁组合处理，没有独立外壳持续状态查询/恢复分支。命令0x0C为`UART_CMD_RECOVERY_IP`，含义是网络参数恢复，不能作为合壳查询或试探发送。工程枚举中的取消报警也不能替代真实恢复状态。参考目录可识别的固件工程/镜像仍是网口AT32，未找到可修改该开关采集逻辑的键盘/锁控板工程或原理图；结论限定为现有提供材料，不能推断厂商协议绝对不存在此能力。

负责人再次指定原工程根目录后，补做整个目录的源码及工程引用核查：扫描72个非厂商库文本/源码/工程输入，按UTF-8或GB18030解码检索；同时解析唯一产品Keil工程的64个FilePath，均在指定根目录内且存在，没有漏向目录外的锁控工程引用。该目录未见独立压缩包、原理图或协议文档。检索回执保存在忽略目录`tamper-legacy-channel-audit-01/hits.json`。新增定位如下：

| 原工程位置 | 实际内容 | 防拆恢复结论 |
| --- | --- | --- |
| `UserApp/UserSys.h:53–60`、`Record.c:173–235` | Path枚举只到7；记录映射无Path8，未知路径落入门磁开/关默认记录 | 原工程本身未实现本板实测Path8防拆映射，更无合壳恢复 |
| `UserApp/NetAPP.c:1369–1376` | 平台0x8416仅在参数0x02时发送UART_CMD_CANCELALARM，一字节参数 | 有取消报警命令通路，不能当条件恢复来源 |
| `UserApp/UART_Comm.c:373–375` | 收到取消报警回包，只把Ack_Flag置RT_OK | 只有命令应答，没有读取或更新外壳状态 |
| `GeneralFun/mqtt/mqtt_client_api.c:471` | `alarmstate`字段只存在于注释掉的JSON添加语句 | 不能作为已实现告警状态上行 |
| `UserApp/UserSys.c:513–524` | 移动、倾倒、充电/移除充电事件分支为空 | 名称/预留枚举不代表报警采集或恢复已实现 |

以上核查不修改外置原工程，不编译或运行其镜像，不发送取消报警指令。确认有用的旧代码是“取消报警命令”而非“合壳恢复”；当前仍缺开关所属板的采集源码/查询合同。

**恢复通道裁决：当前尚无已确认可读通道，R02-D1阻塞，R02-D2禁止接入虚构恢复输入。** 无需再重复同类按压采集来代替缺失协议。下一项有效输入为以下之一：锁控板供应方提供现有“查询当前外壳状态/状态变化上报”的完整串口合同；提供键盘/锁控板源码以增加该能力；或提供开关电气图与可供网口读取的隔离/兼容检测方案。不能未经电气确认直接拉线至AT32，也不能把现有网口镜像写入键盘板。

收到真实通道后按以下合同接入，不预占未知命令号、不提前修改已发布模型：

| 接入项 | 必需合同及验收 |
| --- | --- |
| 输入定义 | 明确按住/松开的电平、采集芯片及引脚、供电域和消抖规则；提供真实拆开及合上帧样本，含方向、命令、长度、校验、协议版本 |
| 当前状态与启动 | 支持当前拆/合的权威快照或查询；仅有边沿不能保证冷启动状态。失联、启动未同步、校验错和不支持版本均为未知，不能合成为合壳 |
| 时序与耐久 | 提供可校验的启动代/序列或等效顺序合同；离线拆合保持发生顺序，旧恢复重放不得覆盖更新拆壳，不用宿主收包时间伪造控制器发生时间 |
| 属性及规则 | 新模型独立持续状态`tamperActive`候选；仅在输入有效时输出true/false，未知不发false。保留`tamperNotice`发生语义，不将旧模型历史重解释为持续状态 |
| 恢复及确认 | 有效true触发、同事故重复保持；有效false自动恢复条件状态，人工ACK保持；随后true产生新事故。旧LockTamperNotice事故迁移须单独审查，不静默清除 |
| 验收边界 | 先以协议样本完成解析/乱序/未知/消抖测试，再审查统一候选并获对应烧录授权，实板验证拆开→ACTIVE→按住合壳→AUTO_RECOVERY→再松开新事故，以及离线重放和重启状态 |

本片完成输入归属核查及接入阻塞定位，**未完成持续状态与自动恢复规则的实物闭环**；未执行新的板端读写、控制命令、接线或烧录，不修改平台现有告警，不提交、不推送。


### R02-MANUAL新防拆通知同事故更新时间实物复验

2026-10-21本片先记录活动事故`01a1586e-dd1f-7da4-8de3-7b1356fa3613`，最近接收时间10:13:27.456、UNACKNOWLEDGED。发现设备OFFLINE，实板运行于phase1、资格未就绪；核对已安装候选后恢复原18444资格的RAM配置，不复位、不烧录，设备恢复ONLINE，连接告警按原规则自动恢复（此为DeviceOffline，与防拆无自动恢复分开）。校时setLockTime成功，UART时钟偏差观察最大约2.167秒。

原队列9/9，先完整证明3条来源已入库再确认，原6条隔离原件保持；运行期间新增两条来源，其中一条时间无效保留。第一次人工K1按住/松开已收到Path8/Sta1→Sta2及语音，但校时后的状态来源占满最后槽位，未生成新的防拆耐久来源，**第一轮失败，不认领平台通过**。随后核对两条可转换状态来源完整入库后确认，7条未确认/隔离来源保留，队列7/9；再次启动采集，请负责人补做一次按住10秒后松开，确认听到拆壳语音。

第二轮新增防拆来源`01a15d03-2b8f-7911-b343-255865c1492b`，原始UART同窗见Path8/Sta1和Sta2各1帧。按精确来源ID/消息ID/正文/1.1.0模型，完成MQTT接收、属性历史、CURRENT事件和影子tamperNotice=1证明。活动防拆仍只有一条，事故ID保持`01a1586e-dd1f-7da4-8de3-7b1356fa3613`；最近接收时间更新为**13:50:51.445**（2026-10-21T05:50:51.445Z），首次激活时间及UNACKNOWLEDGED不变，没有新增事故或自动清除。完整证明后确认本条新来源，队列8→7；原6条和本片新增时间无效来源均保持，未修写原UTC或删除隔离数据。

Console旧页面当时停留在较早读取且刷新按钮处于等待状态，不能认领该窗口五秒自动刷新已通过；主动重载并打开告警页后核见唯一ACTIVE防拆行及13:50:51时间，截图`tamper-same-incident-retest-01/latest-alarm.png`。该页面等待现象作为展示刷新后续复验项保留，不影响本次API同事故/时间及MQTT业务证明。实物ACK后重复通知本片未执行，仍只有前片软件回归证据，不扩大认领。

原始UART、来源、公开API前后告警、逐条证明、确认回执及两轮脚本均保存在忽略目录`tamper-same-incident-retest-01/`。本片仅RAM恢复、授时和精确来源确认；不发开锁/关锁/停响指令，不确认或清除现有防拆事故，不烧录、不提交、不推送。后续优先补ACK后新通知保持及页面轮询等待问题，自动业务回执/队列容量前置仍开放。


### R05-S1 自动业务确认、隔离与满载补报候选

**负责人裁决：本地耐久队列是待上报缓存，平台成功提交原消息后即自动回收，不长期保留已提交报警，也不依赖PC人工清队列。** 本片已完成软件、候选及授权实板迁移，基本自动回收已验证；已完成本次真实“满队列触发报警、恢复后补报及自动回收”验收，异常重启原因及长期稳定性仍开放。

| 切片 | 当前结果 | 具体边界 |
| --- | --- | --- |
| R05-S1-A 事务成功自动确认 | 软件通过，实板基本及满载回收通过 | 属性/事件摄入服务提交后用平台独立身份发布QoS1、非retained回执；失败/回滚不发成功。设备精确匹配消息ID、原模型版本、PROPERTY/EVENT，同一来源派生的全部消息均确认后耐久删除该来源。MQTT PUBACK、语音、人工ACK/CLEAR均不能代替入库确认 |
| R05-S1-B 丢确认补查 | 软件及PROPERTY/EVENT两组实板补查回收通过 | 数据PUBACK后查询原ID，30秒原ID重放周期继续补查；平台查已提交Inbox的设备/项目/类型/显式版本身份，直接补确认，不重跑属性规则。修复活动规则COMPLETED重放不再发布processed导致确认无法补发的路径；未知/旧记录缺身份不冒充成功 |
| R05-S1-C 隔离与主队列满载 | 软件及本次实板满载补报通过 | 无效时间/未知门态来源逐条原样提交到独立9槽隔离区，再回收主队列槽；新报警、开锁记录和门磁边沿在主9槽满时进入独立9槽耐久溢出区，恢复空间后按原ID/原始字节转回发送。不改发生时间，不删除旧隔离来源 |
| R05-S1-D 候选迁移 | 已授权统一写入、整片校验及启动 | PC专用布局3：Boot8KB、应用80KB，新增隔离与报警溢出各2KB，元数据位置和末尾4KB来源/命令日志保留。取消片内压缩恢复缓存，恢复改用PC/J-Link备份；后继更新保护独立存储，禁止直接降级布局2。首次迁移预置两份已提交空银行页，绑定原来源格式/设备/模型身份 |
| TEST-R05-S1 集中实板闭环 | 满载保存、补报及自动回收通过；长期稳定性未关闭 | 新鲜双备份→实际来源迁移计划及摘要审查→统一烧录/整片校验→RAM资格8页与校时→平台属性/事件/告警确认→自动回收；随后断网填满主队列、触发一次真实防拆、接回网络，核原ID/时间补报、同事故更新时间及队列自动下降。过程不人工确认来源来代替修复 |

业务回执固定为`down/uplink/receipt`，正文仅`messageId/modelVersion/kind/status=PERSISTED`；补查固定为`up/uplink/receipt/query`，正文仅前三字段。均继承当前认证设备Topic范围，不接受载荷覆盖租户/项目/设备。新增Inbox两列与摄入事实同事务保存，查询使用本域公开事务服务和RLS，网络发送在事务外；不使用可采样/删摘要的消息日志证明成功。现有Inbox保留90天；超出可验证窗口或缺失身份时保留待上报来源并明确待处置，不伪造确认。

**有限容量边界必须保留：** 主队列9槽、报警溢出9槽、隔离区9槽；普通状态不占主队列最后业务槽，未校时不新增无意义普通快照。主/溢出同时耗尽时仍明确返回FULL并记错误，不静默淘汰未确认来源，不能声称任意长断网、无限报警绝不丢。自动确认消除正常联网积压；有限存储全部耗尽的硬件接收来源无法无限留存，仍需按容量边界验收和监控。冷启动凭据/资格与可靠自主校时也未在本片解决。

候选应用68372/81920字节，静态RAM32272/32768（包含8KB栈，实板峰值待验）；应用SHA256=`61641289d18a8eefafd734d3dc14df51a3652908fdcfb6e0b417f55566d24228`。Boot5788/8192字节；离线包SHA256=`6eaffdcd0f5c0659b2dfd1b369465ca5c9b82b0ea31a4b8edb7ecf2a193b7ef3`。此包使用历史匹配备份建立离线审查材料，不是当前新鲜目标迁移摘要，也没有烧录授权。原Boot11/布局2不能直接运行布局3应用，必须统一迁移，不能仅写应用。

验证证据统一在忽略目录`uplink-reliability-01/`：`host-full-06/host-receipt.json`完整C/BearSSL/TLS/MQTT通过，含真实C客户端收业务回执及发补查；运行层验证部分确认重启重发、PUBACK不删除、全部业务确认耐久回收、主满报警重启后原ID补报及溢出搬移后开锁计数去重。隔离搬移覆盖2050个逐字节掉电切点；原确认/模型迁移的掉电回归保留。`tools-final-04.log`51项PC工具测试通过，含格式3/4/5首次迁移双银行空页、8页资格拒绝、后继保护及元数据损坏恢复保留可靠性分区；`pc3-boot-test.log`使用实际候选整包验证Boot完整性/损坏拒绝/不写缓存。Java定向与真PG的93项业务测试通过（遥测单元25、接入43、真PG25），结果在`receipt-final-java-02.log`；额外调度退出夹具不计入业务测试。完整文档/Java文档一致性门禁通过。后端候选已打包并复制到忽略目录固定位置，未加载至服务。不能把宿主通过代作实板通过。

本片未操作实板、未清除/确认当前报警、未提交、未推送。统一审查材料为忽略目录`uplink-reliability-01/REVIEW.md`和`unified-review.json`；已校验构建/宿主C源码摘要，后续PC工具变动由51项专项覆盖。历史双备份离线演练保留原格式3的3条来源及末尾四页，四份新银行空页可解析；这不是当前实板库存或新鲜迁移摘要。后端冻结JAR SHA256为`e7e444fed9cb26448d6811abab3d3773a2772a9d8f241a385cb3a0a1369a046e`，包含确认身份SQL迁移，尚未启动。下一片只读取得当前实板新鲜双备份和身份/电压/空闲证明，生成实际迁移完整目标摘要，再按对应授权加载平台与集中烧录复验；不得沿用旧候选烧录授权或先人工清队列制造通过。

#### 当前实板进展与满载测试中断（2026-10-22）

上述离线冻结材料保留原阶段事实，后续实板结果以本段为准。已按实际目标授权统一迁移，写后整片摘要为`9bb2c7fab191fa1a10f9de1e6606d759b9ba07742d59043c1269ab33ee3a4933`，温度现场确认正常。生产后端Supplier构造路径漏初始化UPLINK_RECEIPT信号量，导致数据已提交但回执无法发布；补齐初始化并新增生产构造路径回归，红测复现NPE、修复后32项相关测试通过。补充后端固定JAR摘要为`721ce6a90f4e94c198643897bc498441268abe232f27bd7da622376628f9d727`，原冻结候选不追溯改写。

实板收到有效PERSISTED回执后主队列2→0，两条来源均经正常平台API核对消息日志与完整属性历史；7条隔离原件保持一致、溢出0，没有人工确认邮箱、重烧或复位代替回收。证据位于忽略目录`uplink-reliability-install-01/automatic-recycle-01/`（含`proof.json`、`platform-facts.json`），后端补充审查为同目录上级`backend-hotfix-review.json`。

本轮RJ45断开后的只读基线为主0、隔离7、溢出0，RAM置备有效。逐步门磁操作实读主队列0→3→5→6，不能把用户动作次数直接当作保存条数。最后一轮分离/靠近后的读回发现运行毫秒计数从40991331降至67798，phase=1、ramReady=false、error=0；主队列仍6、隔离7、溢出0。重新启动事实成立，原因未确定；本轮未达到主9/9，未请求满载防拆、未证明报警溢出及恢复补报，验收保持未通过。当前保留断网与已有记录，不自动重置、置备或清队列掩盖中断。前后只读证据分别为`offline-full-edge-1792629307/`、`offline-full-close-1792629362/`、`offline-full-before-tamper-1792629449/`（均在上述安装证据目录）。下一步先核对现场是否发生供电/复位操作；已有6条需保留，确认后恢复受控运行并继续真实满载测试。未提交、未推送。

满载复验后续：现场确认未操作供电/复位后，只恢复一次RAM凭据、资格18444及时间，未复位/烧录/人工确认；原6条来源完整保留。恢复后主8/9，真实门磁分离使主9/9、溢出1/9；此时按住K1约10秒再松开，实读新增防拆来源`01a1610e-f8b4-7ace-b5d5-f0751fecd8f5`，发生时间`2026-10-22T00:42:12Z`（北京时间08:42:12），含属性与事件各一消息，主保持9、溢出1→2。接回RJ45后自主重连phase4/error0；11条来源全部通过正常平台API核对消息日志、完整属性历史及事件，所有派生消息均在MQTT观察到原正文（含原ID/发生时间/版本）及对应PERSISTED回执。主9→0、溢出2→0，7条隔离原件逐条一致；未写人工确认邮箱、未清队列。影子含tamperNotice=1；LockTamperNotice沿用事故`01a1586e-dd1f-7da4-8de3-7b1356fa3613`，lastReceivedAt更新为`2026-10-22T00:43:46.820Z`，ACTIVE/UNACKNOWLEDGED保留人工处置语义，不以合壳推断恢复。

本次满载闭环证据：安装证据目录下`offline-full-ready-1792629677/`、`offline-full-tamper-1792629755/tamper-proof.json`、`full-replay-mqtt-proof.json`及`full-replay-result-1792629854/proof.json`、`all-sources-platform-facts.json`、`tamper-alarm.json`、`shadow.json`。此前异常重启中断保留为失败记录，恢复配置后完成的最终满载/重连窗口未再复位；本项通过不等于异常重启已修复、无限容量保证或全部上下行功能完成。下一片按R05-S1-B实板丢确认补查验证继续，异常重启定位仍按此前决定暂缓；不自动执行开锁、恢复出厂或变更锁控/BLE。

#### R05-S1-B 实板业务回执丢失补查验收（2026-10-22）

使用当前布局3应用（SHA256=`61641289d18a8eefafd734d3dc14df51a3652908fdcfb6e0b417f55566d24228`）、模型1.1.0及既有本机后端，未重烧、复位或人工确认来源。初始主0、溢出0、隔离7、phase4/error0。台架TLS桥仅针对本设备一次真实K1通知派生的一条指定种类业务回执注入丢失，保留真实上报与设备上行PUBACK；为避免Broker重传被误认作补查，桥仅消费已丢弃下行包的传输ACK，不向设备伪造任何业务PERSISTED。注入240秒后自动透传，且至少丢失45秒、观察原ID补查后才放行后端实际回执。桥逻辑7项专项通过，覆盖目标范围、非目标透传、超时退出、分帧及两类补查。

| 实板组 | 原消息ID / 来源ID | 实际验证与结果 |
| --- | --- | --- |
| PROPERTY回执丢失 | 消息`01a16150-c5f9-7451-8b08-b677c5860576`；来源`01a16150-c5f9-7aff-ba2b-04c0df856ee9` | 上行PUBACK正常，事件回执正常；属性回执受控丢弃7次，设备补查4次。平台事实已入库时主队列仍1；最后一次原ID补查后收到后端PERSISTED，主1→0，隔离7不变 |
| EVENT回执丢失 | 消息`01a16154-a750-7d14-8aa9-a892ccd7b4ce`；来源`01a16154-a74f-7552-989e-163e67a33298` | 属性回执正常，事件回执受控丢弃5次，设备补查3次。仅属性成功时来源仍保留；最后一次原ID补查后主1→0、溢出0、隔离7不变 |

两组均从实板耐久页提取原来源及派生消息，正常平台API在丢回执阶段及重放后验证消息日志、完整属性历史和精确事件ID；未新增重复历史/事件来替代补查成功，未改消息ID、发生时间或模型归属。两组保留窗口及回收后运行计数连续，未观察到本测试窗口内重新启动；不据此关闭此前异常重启和长期稳定性限制。完成后关闭注入并恢复原采集桥，已观察到恢复后的新正常PERSISTED回执。此验证覆盖真实入库成功后回执丢失，不替代平台未提交/事务回滚、超90天身份保留窗口或多设备并发负例的独立验收。

证据统一保存在忽略目录`receipt-loss-real-01/`：`proof.json`汇总两组判断，`fault.jsonl`记录PUBACK/目标丢弃/原ID补查/实际回执放行；`receipt-withheld-1792634063/`、`event-withheld-1792634317/`为丢回执期间实板库存及转换清单；`after-query-1792634146/`、`event-after-query-1792634400/`为自动回收后库存；`platform-facts-during-withhold.json`与事件对应文件为入库证据，`restored-normal-receipts.json`为环境恢复证明。接续顺序回到总览P0-4：R04-B1 cancelLockAlarm停响合同、运行资格与命令链路复核，再按现场准备情况执行停响/复响实物验收；不把本片上报通过当作下行命令通过。未提交、未推送。

本片收尾验证：`verify-docs.py --base-ref HEAD`通过，包含935份文档链接、Flyway静态检查、暂存/工作区空白及Java文档一致性；后端门禁构建成功，不将门禁中的调度退出夹具计作业务回归。`git diff --check`通过。

#### R04-B1 cancelLockAlarm实板链路复验（2026-10-22，链路复验完成、停响闭环未通过）

旧参考工程NetAPP.c的0x8416分支仅在参数02时发送UART_CMD_CANCELALARM，UART_Comm.c将对应回复映射为RT_OK；该来源确认UART0A/02编码，不单独证明物理声音已经停止。当前固件控制器接收阶段也明确不报告SUCCEEDED。现场已确认K1松开、仍周期播报拆壳；开始前实板主/溢出0、隔离7、phase4/error0，公开API无未终态命令。保持同一固件，仅受控复位并临时置备18460（原18444加停响操作位16），OPEN/CLOSE保持关闭；未烧录、未人工确认来源或后台事故。

公开API只创建一次`cancelLockAlarm`，命令ID=`01a16160-5289-751b-b402-678d5f100cd4`。实板映射验证后的控制缓存记录operation4、UART command10/payload02、state4（RECEIVED）、controllerAck1，表明已得到控制器接收确认。平台acknowledgedAt=`2026-10-22T02:11:05.861Z`，同ID派发3次后终态TIMED_OUT/RESPONSE_TIMEOUT；不新建ID重发，不将该ACK改写为停响成功。原LockTamperNotice事故仍ACTIVE/UNACKNOWLEDGED，未因停响命令清除。控制宿主向量通过，不能替代现场声音观察。

当时请求保持K1松开观察至少3分钟，区分下发时是否正播报、是否被中断、后续是否再次播报；现场反馈、再次触发及默认资格恢复结果见下方收尾。R04-B1保持未通过，最终已恢复18444默认资格。证据位于忽略目录`cancel-alarm-real-01/`，含`accepted.json`、`terminal-command.json`、`command-observation-*/control.json`、`alarm-after-command.json`及`current-proof.json`。未提交、未推送。

R04-B1现场收尾：负责人反馈下发时没有正在播报，观察期间又听到“锁壳已拆开”，周期估计约5分钟（非参数读回）。这证明未持续禁用周期提醒，但不证明“中断正在播放语音”失败，因为该场景未被覆盖；此前3分钟无声本身也不足以判定停响有效。后续观察窗至少覆盖一个约5分钟周期，建议6分钟；取消当前语音与持续抑制提醒的范围仍须核定，不能自行承诺永久停响。随后K1按住约10秒再松开，重新听到语音；新事件`01a16167-e1da-7d46-a720-0c63ef8687bc`按原参数与发生时间入库，同一事故`01a1586e-dd1f-7da4-8de3-7b1356fa3613`仍ACTIVE/UNACKNOWLEDGED，lastReceivedAt=`2026-10-22T02:19:20.605Z`，未误清警。

本轮已在命令终态后受控复位并恢复18444默认资格，OPEN/CLOSE及停响操作均关闭，原固件未变；恢复后phase4/error0、正常业务回执重新出现，主/溢出0、隔离7条逐项一致。最终证据为`cancel-alarm-real-01/final-proof.json`、`physical-observation.json`、`retrigger-proof.json`、`restore-1792635637/`和`after-restore-1792635692/`；临时资格不再保持启用。R04-B1继续未通过，下一步先核定0A/02停响持续范围和可观测完成合同，再针对真正开始播报的时刻安排受控命令；不能把接收ACK直接提升为SUCCEEDED或换ID盲重试。未提交、未推送。

#### 已实现命令默认开放及固件业务限制移除候选（2026-10-22）

控制计划不再使用verified_operations屏蔽任何已实现命令；设置延时不再依赖READ_DELAY资格或PC范围，蜂鸣与语音不再检查允许位图。用户编号255、时段、日历及日期顺序不再由固件作业务拒绝，编码仍保证单字节不溢出、密码协议不被静默改写。JG-M01运行层默认启用全部已实现操作、已确认旧锁控回执兼容及防拆发生通知，旧PC位图为0也能初始化；查询、控制、日志、回执与重启去重继续保留。忙、未知状态、容量不足、过期/重复或报文不完整仍返回实际执行错误，不能虚报动作完成；这不是另设账号权限。

新回归覆盖所有13个UART控制操作在功能位图/蜂鸣/语音名单全0时均能形成合法计划，覆盖延时/蜂鸣单字节范围、编号255和日历字段原字节转发；控制器接收ACK仍不能直接报告停响成功。完整C/ASan/UBSan、真实宿主TLS/MQTT及业务回执/耐久队列回归通过；PC工具、资源及模型模板44项回归通过。第一次宿主运行因旧防拆资格用例断言不符失败，原日志保留，改为验证默认防拆通知后最终完整回归通过，不抹去失败证据。

候选应用68044/81920字节，静态RAM32272/32768；SHA256=`d7620083559e598190c76cfa917a5cbade2b757baca87092df4d36a0a11ee90a`。AXF/HEX/BIN一致，仍绑定当前布局3 Boot共享ABI，不变更Boot或可靠上报分区。离线审查材料在忽略目录`commands-default-enabled-01/REVIEW.md`、`review.json`，构建`app-01/`、最终宿主`host-final/host-receipt.json`、PC回归`python-regression.log`。模型模板更新未来命令说明及蜂鸣0..255协议编码范围，未直接覆盖已发布1.1.0模型；后续模型规则需要按公开发布/绑定流程变更。

本轮没有烧录、复位、下发锁具动作、修改平台角色、提交或推送。当前实板默认资格关闭造成的失败仍属于旧固件事实；下一步先取得新鲜双备份，核对布局3保留页与目标完整摘要，再按对应审查授权统一烧录和实板上下行回归。冷启动凭据/时间仍使用既有PC辅助流程，不将取消功能限制扩大为该配置耐久问题已解决。主动关锁、停响完成合同及长期稳定性仍按未完成项继续推进。

#### 默认开放候选授权烧录与启动验证（2026-10-22）

负责人明确“烧录”后，读取新鲜一致双备份，原整片SHA256=`a0e69d4831541efe5bcdd745452a9e6106fb171f25b33630487c11f4f414c432`。沿用同一测试板既有参考电压例外，本轮探针3.749V，未新增电压实测。当前布局3仅写应用0x08002000起81920字节及元数据0x0801E800起2048字节；Boot、0x08016000至元数据前可靠性存储和末尾业务页逐字节保留。写后整片SHA256=`7c2a7669d6b7e7a2572034f6e5e19ae61be7737d0138e6861575c40a13c21e59`匹配实际计划，应用SHA256为上节`d7620083…11ee90a`。此摘要是写后、启动前快照，不拿它要求运行期业务页永不变化。

完成受控复位及新UTC/熵/凭据置备；特意保留旧配置verified_operations=0、蜂鸣位图=0、语音名单空，不需要临时打开动作资格。实板运行层有效位图32767，全部已实现控制操作及已确认JG-M01兼容/防拆功能默认启用，phase4/error0、IP192.168.1.61；现场确认温度正常。只读命令readDoorState、readFirmwareVersion、readRelockDelay均SUCCEEDED，分别读到doorOpen=true、networkVersion=2.2.0-dev/controllerVersion=14、回锁5秒；不把查询成功替代所有动作成功。新的属性及PERSISTED回执已观察，平台影子更新；主0/溢出0，隔离7条原件逐项一致。本轮未自动执行开锁、关锁、停响或恢复出厂，未改变平台角色及已发布物模型，未提交、未推送。

证据位于`commands-default-enabled-01/install-01/`：`backup-proof.json`、`authorization.json`、`plan/pc-upgrade-plan.json`、`flash/execution-receipt.json`、`startup/`、`after-startup/`、`readonly-commands.json`、`fresh-mqtt-proof.json`、`shadow-after.json`与`verification.json`。上节“尚未烧录”为离线阶段事实，此段为当前实板状态。下一步可直接经平台联调已实现动作，不再写PC功能资格；仍需按原计划逐项验证开锁/关锁/停响的物理动作和真实终态。参数不能编码、设备忙/通信/容量等实际失败继续如实回传，不以默认开放伪报成功。

#### 默认开放实板：关锁未知状态长期占槽导致后继开锁失败（2026-10-22）

负责人提供11:01关锁超时及11:02两条开锁失败后，只读核对公开API、MQTT及当前候选RAM。关锁`01a1618e-4713-7514-b3b7-3bc0264429cd`为TIMED_OUT/RESPONSE_TIMEOUT，平台acknowledgedAt仅证明AT32接收；实板slot3 operation=CLOSE、UART02/0100、state=UNKNOWN、controllerAck=0、control.active=3，运行数分钟后仍占槽。11:02:26命令`01a1618f-5808-72dd-98b1-0cadc66a7416`与11:02:45命令`01a1618f-a124-752a-9f56-611bc10fbcc7`均FAILED/CONTROLLER_BUSY，并非PROTOCOL_UNQUALIFIED；两条失败没有形成新的锁控执行槽。此前开锁`01a1618e-1598-74d0-a832-48b4f2861967`已在平台成功，当前固件摘要仍为d7620083…11ee90a，phase4/error0，未发生资格回退。

源码原因：tl_lock_control_poll超5秒只将状态改UNKNOWN，未结束active占槽；后续新ID始终在begin_checked的active判断处返回BUSY。未知结果的持久记录和同ID不得重复执行应保留，但不能以无限占槽替代完整超时生命周期。列为当前优先修复：分离未确认执行历史与有界串口占用/迟到回包隔离，未知关锁不伪报成功，后继命令能够在明确边界后正常处理；增加“关锁无回包→平台超时→下一条开锁”和迟到A2不得匹配新命令的回归，完成新候选再按授权烧录，不靠反复复位掩盖。证据在忽略目录`command-busy-diagnosis-01/`的`live-control.json`、`commands.json`、`mqtt.json`及`preceding-open.json`。本轮只读，未补发锁具动作、复位、清历史或烧录，未提交、未推送。

#### 超时占槽及迟到回包隔离修复候选（2026-10-22）

负责人要求修复后，红测复现旧代码关锁超过5秒仍active占用。新状态机在主循环到期后标UNKNOWN、释放active并记录回包歧义；不清未知历史、不重发原ID、不重置功能默认策略。RAM执行槽与耐久幂等分离：已落盘未知动作可回收RAM槽，未落盘查询只在原ID过执行窗口后回收。连续9条未知动作和9条超时查询覆盖8槽再利用，旧ID回放无UART重发；15条耐久日志仍有限，不能声称无限未决命令无容量限制。

UART通用A2无事务号，不能通过“清槽/等待几秒”假定迟到ACK已消失。有前序未决时，A2不完成新CLOSE、不为Path0旧锁控OPEN推断提供ACK前提；同类未决09延时回复和0A停响回复也不能误关联新指令。原记录保留UNKNOWN；新OPEN有独立Path1/新计数证据时仍可完成且先提交开锁来源。迟到回包中首次负/正ACK顺序、计数、时间与同ID重放等既有边界继续保留。运行时到期和帧处理内到期均写耐久未知状态；未决历史重启后恢复隔离。对于新生成“已收到接收ACK但物理效果未知”的记录，在UNKNOWN结果中保存接收事实标记，不冒充SUCCEEDED；重启后不会把这类记录误当成仍缺串口回复。旧UNKNOWN缺少该细分事实时保守处理，不自动修改旧记录或伪造关联。

完整宿主回归通过，覆盖“关锁无回包→释放→新OPEN发送→迟到A2忽略→真实Path1完成”、跨重启隔离、同ID不再执行、专用迟到回复、9个RAM槽循环及ACK-only未知语义；PC工具/资源/模型44项通过。红测与中间结果均保留。新应用68368/81920字节、静态RAM32272/32768，SHA256=`a7affb1fe5151729a260625e4a745038fbdb4468c4865c7f0b2f5c1b906e0d9a`，AXF/HEX/BIN一致，固定Boot和布局3未变。审查与回执在忽略目录`command-timeout-isolation-01/REVIEW.md`、`review.json`、`red.log`、`host-final-02/host-receipt.json`、`python-regression.log`及`app-final/build-receipt.json`。

当前实板仍运行d7620083…11ee90a，尚未写入本修复，旧关锁槽不会凭软件构建自动释放。下一步新鲜双备份、实际目标摘要和保留区审查后，按此候选授权烧录并复验。必须保留协议限制：无独立完成事实时新动作虽然可发送，仍可能UNKNOWN/平台超时，不能保证旧无事务号协议下所有动作都能自动成功；本片不等同主动关锁/停响及全部下行父项验收通过。用户原有“所有已实现命令默认启用”策略继续有效。本轮未连接探针、未复位、未清历史、未发新锁具命令、未提交、未推送。


#### 超时占槽修复候选实板烧录与启动核对（2026-10-22）

用户明确授权“烧录”后，已将上述 `a7affb1f` 最终候选写入正常新板。新鲜128KB双备份一致，原整片SHA256为 `05ed805cfc2bc59b701980bc5d4063369fdd74eca3149d9236a69fd6dabe5f31`；实际写入应用区81,920字节及元数据2,048字节，整片读回SHA256为 `3878ea13be1c14d323f8958a69866f4c627641b4ce0aad2a43436db9dd684496`，与目标完全一致。Boot、可靠性存储和末尾4KB业务页写前后均保留；沿用本测试板既有VTref例外，本次探针读数3.752V。

受控启动、重新校时及RAM置备完成；用户确认温度正常。实读阶段4、错误0、CPU运行、IP为192.168.1.61。平台 `readDoorState`、`readFirmwareVersion`、`readRelockDelay` 三项均SUCCEEDED，分别返回doorOpen=true、控制板版本14/网口版本2.2.0-dev、5秒。新启动窗口取得5条MQTT属性报文，影子包含online、doorOpen、unlockCount=11、bleConnected及已有通知字段；不把影子中既有通知当作本轮新报警证据。

启动后命令活动槽为0，旧命令日志和隔离原件逐字节保持；旧UNKNOWN引起的回复歧义标记保留，未改写历史为成功。证据位于本地忽略目录 `.private/at32-validation/command-timeout-isolation-01/install-01/`，包括授权、双备份、实际计划、写入回执、启动回执及verification核对。本轮未自动开锁/关锁；“新动作超时后实际释放、迟到回包不串单”的实板动作复验尚待进行，不能继承宿主测试作为实板验收。无事务号的UART回复仍受前述相关性限制，未知结果继续如实上报。未提交、未推送。

#### 超时释放实板验收与迟到回复证据边界（2026-10-22）

本轮按用户“实板验收”要求，未重烧、复位、清日志或改RAM状态。先核对当前a7affb1f候选、phase4/error0、活动槽0、UART解析错误0及连续心跳。现场确认门磁靠近、锁已锁住且可观察。基线同时发现本轮前已有一条OPEN（01a161b2-5780-7f1a-98b5-9781c26dcf01）为UNKNOWN，计数11→12，不能推断该动作已获得命令关联完成证据；保留该未知历史，本轮不为了重新开锁清除其保护。

公开API只创建一次closeLock（01a161c4-30b2-7276-92b4-44098c463bf7）。连续只读采样先见PENDING/活动槽4，首次观察UNKNOWN距发送tick为5174ms，活动槽同时归零；这是采样上界，不是精确超时触发时刻。随后在原CLOSE尚未平台终态时创建readRelockDelay（01a161c4-49be-73d2-9a8f-c85f799d5aa0），通过UART09专用回复SUCCEEDED、返回5秒。原CLOSE仍经平台同ID三次派发后TIMED_OUT/RESPONSE_TIMEOUT，实板缓存始终仅一个该ID、startedTick未改变、没有重新占槽；这些证明同ID重放没有重新启动执行状态，不单凭缓存认领线上UART发送次数已测。最终活动槽0、运行计时连续，未用复位掩盖占槽。

本片“真实超时后释放槽位、后继串口查询可成功”通过；“后继OPEN实物完成”因既有未决OPEN未执行。整个观察窗口A2计数保持1→1，没有新通用ACK，无法将未发生串单认领为实际迟到A2隔离通过。迟到回包隔离仍只有此前确定性宿主回归通过，完整实板验收待可控UART延迟/重放工具或真实迟到帧取证；当前只有J-Link，未向接收RAM伪造帧、未将合成注入当真实锁控回包。主动关锁功能仍未通过。

证据位于忽略目录 `.private/at32-validation/command-timeout-isolation-01/real-acceptance-01/`：baseline、逐次trace、命令受理/终态、前后业务尾部及proof；trace即时落盘，观测有界，不长期挂起探针。未提交、未推送。现场随后反馈本次关锁时“有语音或机械动作，温度正常”，原文保存于human-observation.json。此答复未区分语音与机械动作，也未单独确认最终锁舌位置；测试前已锁住，因此不认领已证明由打开到锁住的主动关锁转换，平台TIMED_OUT仍保留，主动关锁完整闭环未通过。

#### R04关锁／停响接续与证书失效修复（2026-10-22）

当前超时释放已实板通过，真实迟到帧重放仍待验，不以父项完成为进入R04的前提。主动关锁需实际打开→主动关闭及独立完成关联，仍不能借自动回锁或已经锁住时有声音收口。停响分别验证当前语音中断、至少6分钟周期复响及平台结果，不因停响清除防拆事故。

现场本轮重新上电后，发现RAM配置丢失，恢复一次配置后连接不稳；用户只拔插RJ45后又读到运行计时回退和phase1，现场明确“只动了网线”。保留此次非人工断电的重新启动事实，未认定原因或修复长期稳定性。随后按现状再恢复一次配置。初次触发Path8时仅用板级phase4（TCP连接）作就绪条件不充分：cancel-closeout-03命令未进入实板缓存、无对应MQTT采集，平台超时；该次现场“完整播完”不能当停响效果失败。后续改为新鲜上行与只读查询通过后才开始测试。

进一步定位TLS错误54为BR_ERR_X509_EXPIRED。原本机server.pem于2026-10-22T03:56:44Z（北京时间11:56:44）到期，CA私钥未保存，无法续签；本次保留旧证书和原设备身份，生成独立新测试CA及30天证书，沿用server私钥，重启已核定的本设备TLS桥，受控复位并重新置备RAM信任锚。未改固件或放宽证书/主机名/认证/ACL校验。重启前后命令日志逐字节一致；来源页有运行写入，原脚本要求整个4KB都不变而断言失败，原件保留，后以分区比较明确不是PC Flash写入。恢复后3项查询SUCCEEDED，新的属性及PERSISTED可见。证据为command-timeout-isolation-01/tls-renewal-01/；其verification脚本部分字段仍比较本次烧录前旧快照，不能将这些false解释为本次续证破坏历史，直接前后比较以startup/business-comparison.json为准。

有效停响复验：在新鲜上行和三查询通过后监听Path8，检测到发生后68ms内HTTP受理一次cancelLockAlarm（01a1622e-adb8-7998-b574-34403a19f39d）。1209ms后首次读取已见实板operation4、UART0A/payload02；此时A2计数由0增至1，reply_taint=5，controllerAck保持0，未把不能关联的通用ACK提升为完成。约5102ms的首次UNKNOWN观察时活动槽归零，平台同ID三次派发后TIMED_OUT。现场回复“完整播完”，未观察到中断；没有同步音频边沿，仍不能证明UART实际发送时语音尚未结束。该次提供真实无事务号ACK被隔离的证据，但不是对旧帧施加可控延迟的实物测试，真实迟到重放项仍不关闭。

证据为忽略目录command-timeout-isolation-01/cancel-closeout-04/的baseline、dispatch-timing、command-trace、terminal、MQTT与proof。保持K1松开，至少6分钟复响观察待现场反馈；期间不追加停响命令。R04-B1尚未通过，closeLock主动动作及完成合同继续开放。本轮未提交、未推送。


#### R04声音与R06密码用户测试接续（2026-10-22）

现场补报14:01及14:06均再次听到“锁壳已拆开”，归属cancel-closeout-04复验后的K1周期提醒；两次按人工分钟记录相隔约5分钟，证明周期提醒继续，不是设备参数或精确音频计时读回。该反馈足以证明未持续抑制周期播报，不代表已观察完整6分钟无复响，也不能证明命令送达瞬间语音仍在播放；原平台TIMED_OUT保留，停响父项未通过。

本片先取得readRelockDelay实际SUCCEEDED，确认MQTT命令链路可用及实板活动槽空闲，再仅发一次playVoice(voiceId=11)，命令01a16234-9899-73f8-b9ee-2aed9ef47138。原工程NetAPP.c第812行及CH395/UDP调用将UART07/0B明确标为按键声，本次实板缓存核对command7/payload0B，现场明确反馈“有按键声”。物理按键声音通过；平台同ID三次派发后TIMED_OUT，controllerAck0、reply_taint5，未知状态后活动槽0。不能将现场听到声音直接写成平台SUCCEEDED，也不能据此认领完整语音编号表。证据为忽略目录command-timeout-isolation-01/voice-buzzer-user-01/的preflight-query、受理/trace/终态及proof。

setBuzzer仍缺UART04具体开/关码、原值读取与恢复合同；旧BEEP_OFF_ON仅透传Oper，原0x8500上层字段与下层码不能混同，既有标准协议审计也登记过该字段歧义。本轮未盲发0/1/2或将猜值写成已确认操作，固件仍默认接收协议字节，不新增允许名单。密码增删方面，现场两次确认无法确认空闲用户编号；当前15命令无用户枚举/空闲槽查询，不能从云端无记录推断实体锁不存在该编号。本轮未生成测试密码、未发送登记/删除、未覆盖原用户，R06登记→实际开锁→撤销→拒绝链路保持待验。

本片把可执行的已知按键声正例完成，并登记另外两组的真实输入缺口。后续需已确认蜂鸣操作与可恢复原值，以及可确认专用空闲用户编号/供应方的非覆盖登记合同；声音与用户写入的命令完成关联仍须单独解决。未烧录、复位、提交或推送。

#### DEV-R04-RESULT 结果未知主动回报候选（2026-10-22）

本片针对实物有声音而后台最终超时的明确缺口：原实现超时释放UART活动槽、保存耐久UNKNOWN，却不更新MQTT命令ACK，平台仍按三次派发等待。新增tl_command_unknown及客户端排队接口，超时、ACK-only无完成事实、可能部分发送及重启后UNKNOWN重放均使用现有FAILED回复，错误码EXECUTION_RESULT_UNKNOWN，output为空。FAILED在此表示本次命令未取得可确认的完成结果，不断言物理动作未发生；原耐久状态保持UNKNOWN，旧未决OPEN不清除，不能换ID盲重发。无需修改已发布物模型或引入虚构SUCCESS。

回复缓存仅由ACK转终态；生成的原messageId/正文在重复下发和丢PUBACK重连时保留，迟到完成不能将已报未知改写SUCCESS。完整C/ASan/UBSan及TLS/MQTT宿主回归通过，新增真实传输的UNKNOWN正常/丢确认两组与原SUCCESS两组均通过；运行层覆盖通知一次、原ID重放不执行及未知终态不提升。host-01旧断言失败保留，最终host-final通过。工具全量初次178项中1项因原测试仍期待防拆EQ0自动恢复而失败；已按用户既有人工清除裁决将该断言改为LT0，并验证合法0/1均不自动清除，业务模板未改，最终178项全量工具回归通过；文档静态门禁及空白检查通过。

Keil内嵌ARMCC5.06u6/build750许可构建通过，应用68,908/81,920字节，静态RAM32,272/32,768，AXF/HEX/BIN一致；应用SHA256为b9aae95f31571e43ab79d8cdfe61f70588f8455fc492131dbfde97a793b35a44。独立ARM Compiler目录因缺独立许可拒绝，改用本机Keil已授权编译器，没有绕过许可。主机回归与ARM源码摘要已逐项比对。证据为忽略目录command-unknown-report-01/的REVIEW.md、review.json、host-final/、app-01/及Python日志。

这是未知结果报告修复，不是主动关锁/停响/语音等成功终态关联已解决；旧协议无事务号的限制及蜂鸣操作码、专用密码用户输入缺口继续保留。当前实板仍a7affb1f候选，本片未访问探针、烧录、复位或下发动作；当前后端真实摄入与新候选实板终态仍待验证，未生成实际写入目标，不继承旧烧录授权。下一片先做新鲜双备份、保留区/实际目标摘要审查，按新候选授权烧录后检验未知错误明确入库、同ID不重做、迟到回复不提升及业务日志保留。未提交、未推送。

#### DEV-R04-RESULT新鲜双备份与实际目标审查（2026-10-22）

已只读核定实板仍为a7affb1f候选、phase4/error0、RAM就绪、IP192.168.1.61，平台无未终态命令。新鲜两份128KB备份逐字节一致，SHA256为92feae4c7d7c2fef730a88c7d3fda6438067a2eb9770cd3faa3aff08f1316b72；探针4025066983，报告VTref3.696V，沿用同测试板既有参考电压例外读取，不修改标准上限。

新应用b9aae95f…3b35a44已组包，实际整片目标SHA256为ce8e738e2c3516f7a23fe3eb976f4df04dd685e42ecf1eaac5b5a59aaef3c876；仅写应用81,920字节与元数据2,048字节，共83,968字节。已由现行执行计划校验器核定范围，Boot、隔离区、溢出区、保留空间、末尾主队列与命令日志均逐字节保留。无来源迁移、清日志或人工对账。

审查文件为本地忽略目录command-unknown-report-01/install-01/REVIEW.md、unified-review.json、source-verification.json与plan/。源码门禁先发现最终宿主回执后的旧防拆测试断言修正，已保留唯一差异及178项最终回归证明；所有ARM构建源码未变化，不覆盖原冻结回执。后续写前重新读取必须匹配计划源图像，否则停止并重新审查，不用旧备份覆盖运行期间新增来源。

本目标尚待对应授权，未烧录、复位或发送设备命令。获准后整片写后核验，使用已续期测试CA置备RAM与可信时间，先核温度、新鲜MQTT和三查询，再由现场观察一次playVoice(11)的未知结果明确回报／原ID重放／槽释放；不自动开关锁、恢复出厂、修改密码用户或升级锁控/BLE。未提交、未推送。

#### DEV/TEST-R04-RESULT实际烧录与未知结果回报实板通过（2026-10-22）

用户确认温度正常、供电稳定且空闲，并明确批准上述实际目标后，写前再次核平台无未终态命令、新鲜双备份与计划源摘要一致，仅写83,968字节。整片读回SHA256为ce8e738e2c3516f7a23fe3eb976f4df04dd685e42ecf1eaac5b5a59aaef3c876，完全匹配批准目标；Boot、可靠性存储与末尾业务页保留。首次启动辅助仍引用app-final旧目录，在复位前停止；修正为本候选app-01后，在独立startup-02证据目录受控启动并用已续期CA恢复RAM、新鲜UTC/熵，未重复烧录。用户确认温度正常。

当前实板应用b9aae95f…3b35a44，phase4/error0、IP192.168.1.61。readDoorState、readFirmwareVersion、readRelockDelay均SUCCEEDED，返回门磁false、网口2.2.0-dev/控制器14、5秒；取得启动后新鲜MQTT属性，旧命令日志及隔离区逐字节保持。

在单次动作授权内，仅创建一次playVoice(11)，命令01a1624d-eaaa-736a-9302-897ef1115460，现场明确“听到按键提示音”。平台acceptedAt=2026-10-22T06:30:35.946722Z、completedAt=06:30:41.430Z，终态FAILED，failureCode=EXECUTION_RESULT_UNKNOWN，attemptCount=1，未等到三次派发或RESPONSE_TIMEOUT。实板来源状态仍UNKNOWN、活动槽0，采集窗口运行计时连续；同Idempotency-Key再次提交返回原ID和原终态，没有创建第二个命令。此API幂等重放不冒充再次向UART投递同ID的线缆测试。

最终只读核查13条原命令记录的完整ID/摘要/状态/结果逐条保留，新日志14条（新增本次语音）；隔离区原件保持，phase4/error0。真实MQTT含该命令及回复，正常API明确保存未知错误。证据为忽略目录command-unknown-report-01/install-01/的flash、startup-02、verification、execution-summary，以及voice-acceptance-01/的受理/终态、逐次trace、API幂等重放、MQTT及proof.json。本子片“结果未知主动上报并停止重复派发”实板验收通过。

仍不认领自动证明语音成功、主动关锁或停响闭环、真实迟到帧重放及长期稳定性通过；FAILED/EXECUTION_RESULT_UNKNOWN不应被解释成动作一定未发生。下一片继续处理原UART无事务号的完成关联和设备结果展示；蜂鸣操作码/恢复合同、专用空闲密码用户仍缺输入。未自动开关锁、改用户、清历史或升级锁控/BLE；未提交、未推送。


#### TEST-R04-A 密码开锁后主动关锁实物对照（2026-10-22）

沿用已安装b9aae95f候选，不重烧、复位或清日志。先通过正常平台查询确认readRelockDelay=5秒，实板phase4/error0且活动槽空闲；现场确认可配合、门磁靠近。仅被动等待一次实体有效密码开锁的Path3/Sta1及新计数，再自动创建一次closeLock，没有另发远程OPEN或改变回锁延时。平台命令01a16254-dd5e-7cbe-ae53-b766126976d6，检测密码来源后71ms内HTTP受理，807ms后首次实板采样已见operation1、UART02/payload0100。以上相对采样时刻不当作精确机械动作或UART边沿时间。

现场明确反馈“实际开锁，很快出现独立关锁动作，已回锁”。结合5秒参数与快速下发，本片取得“密码开锁后出现快速独立关锁动作、最终锁住”的人工实物正例，不能继续写成从未观察到主动关锁；但缺同步机械传感/波形，仍不把人工观察转换为固件自动SUCCESS。

本轮A2计数1→1，没有新的通用ACK，controllerAck0，reply_taint5。首次UNKNOWN采样距发送tick5339ms，活动槽归零；平台只有1次派发，最终FAILED/EXECUTION_RESULT_UNKNOWN，没有三次超时或后继永久BUSY。采集计时连续、phase4/error0。结果收口为“主动关锁人工动作正例通过；控制器完成回包与平台成功关联未通过”，不能将UNKNOWN改成已成功，也不能仅修改UART02编码来假装解决。

证据位于忽略目录command-unknown-report-01/close-after-password-01/：原延时查询、baseline、受理/时序、UART摘要/命令trace、平台终态、前后业务尾部、MQTT与proof。剩余有效工作是取得锁控板主动关锁完成反馈/位置查询合同，或在可用工具条件下同步采集TX/RX与机械动作；本轮不重新猜参数或换ID重复动作。未改用户、停用报警、清历史、烧录、复位、提交或推送。

#### DEV-R04-FEEDBACK 完整接收取证与锁控反馈边界（2026-10-22）

负责人要求解决反馈关联、避免重复动作后，先只读复核现有源码和保存回执，未再次开关锁。确认生产UART业务解析器仅接受01/22、A2/1、09/1、0A/0或1，其余帧整段跳过；此前只有A2计数的动作记录无法排除未映射的专用帧，不能据此直接断言锁控无回复。旧参考UART_Comm.c仅以A2结果置Ack_Flag，09/0A另有分支；未找到能将CLOSE或声音动作绑定到命令ID的独立完成定义。

新增只读完整回包取证工具（`jagonzn-device-sdk/at32/tools/native_uart_feedback.py`）及回归（`jagonzn-device-sdk/at32/tests/test_native_uart_feedback.py`）。工具按已安装候选MAP校验lock_head、lock_rx和溢出计数的地址/尺寸，只读接收环；单次最多60秒/64KB，最多64条非心跳摘要，记录所有方向/命令/长度/校验，不把负载中的55AA当新回复，不输出任意密码/卡负载。原始接收字节仅保存在受限Git忽略目录；异常仍保存部分摘要。头指针不稳定样本跳过，记录采样空洞与溢出；接收环整圈覆盖无法排除，因此明确captureCompletenessProven=false，不以未观察到某帧证明协议绝对不存在。工具不写RAM/Flash、不复位、不直接发UART，不把摘要自动解释为SUCCESS。

先以一次正常平台readRelockDelay校准：平台SUCCEEDED，15秒采集取得15个心跳和方向1、命令09、长度1、校验正确的05回复。随后仅对已知按键声playVoice(11)进行一次新的完整接收取证，不要求重新做人工声音验收、不重做开关锁：14个心跳及方向1、A2、长度1、校验正确的00；该窗口未观察到07专用回复。平台正常收到EXECUTION_RESULT_UNKNOWN。证据分别在忽略目录command-feedback-capture-01/、command-feedback-voice-01/的uart.bin、samples.jsonl、feedback.json、query.json和proof.json。此片确认“可采到回复且平台可接收结果”，不把此次A2强行与无事务号旧未决历史唯一关联，更不把接收事实转成动作完成。

全量186项工具回归通过（新增8项，包括方向/未知命令、完整跳帧、校验、越界、心跳不挤占回复、环回绕、候选MAP与异常落盘），日志位于command-feedback-capture-01/python-regression.log。生产固件未修改，实板仍b9aae95f候选；本片无新固件构建/烧录，不继承为新的机械动作验收。

**当前阻塞已明确且负责人确认暂时无法取得供应方资料。** 自动成功闭环需要键盘/锁控板提供以下事实之一：带原命令类型及事务/会话身份的完成回复；或已核定的权威动作完成/位置查询，并能排除旧回复误关联。需明确A2/00是接收还是执行完成、CLOSE专用反馈、停响范围（中断当前语音/持续抑制）及异常结果。没有这些定义，现有纯网口软件不能从通用ACK、听到声音、门磁或时间经过推导自动成功。未知结果明确回报保持正确降级；不清除taint/旧UNKNOWN，不把API人工观察改写为设备成功，不继续重复相同动作或换码盲试。DEV-R04主动关锁/停响完成关联保持未完成，待供应方协议/源码或可解释的新反馈证据接续；无需再让负责人重复确认已知声音或机械动作。未提交、未推送。


## 2026-10-22 TEST-R02 密码试错真实上行与平台告警验收

本轮保持实板应用 b9aae95f，不烧录、不复位、不创建或删除密码用户。负责人实际输入错误密码5次，确认键盘随后“暂时锁定”；没有继续试错或发送开关锁命令。锁控原始UTC在准备阶段通过一次正常setLockTime校准。平台专用规则 JG-M01实体密码试错验证（01a16268-7786-7fb3-8bd3-980bf76262bf）无外部通知绑定，使用passwordTrialNotice EQ 1触发、LT 0禁止凭静默自动恢复，保持启用。

本次发生时间为北京时间15:01:44（UTC 07:01:44），真实来源01a1626a-6dc7-7f12-afe3-9223dab3ce6b：属性消息01a1626a-6dc8-7217-87f3-dc5d9cf2f066包含passwordTrialNotice=1；事件01a1626a-6dc8-7c01-b36b-df5838313bf0为passwordTrialLimit，rawRecordType=13。已按正常API核对精确属性处理消息、完整时间窗口属性历史、精确事件详情及来源ID，模型绑定和入库均为1.1.0；影子passwordTrialNotice=1。告警01a1626a-6ee0-7333-9a6e-3100d399a25d为LockPasswordTrialNotice、ACTIVE/UNACKNOWLEDGED，ACTIVATED生命周期精确关联该属性消息ID和发生时间。

属性和事件均观察到PERSISTED业务回执；随后只读队列页确认本次来源已自动回收，未人工确认或清队列。读回时主队列2、溢出0、隔离归档9；仅证明本次来源已回收，不声称全队列清空或归档条数与旧批次相同。运行phase=4、error=0。证据位于忽略目录 .private/at32-validation/password-trial-real-01/：proof.json、business-proof.json、trial-mqtt.json、business-receipts.json、event-detail.json、shadow.json、alarm-lifecycle.json及reclaim-read/。60秒原始UART有界窗口未包含Path6帧，不能据此否认该来源或宣称本轮完成了Path6原始帧复验；本轮通过项依据实际MQTT来源与精确平台业务事实。

本片通过范围：实物5次错误输入后暂时锁定、试错通知属性与事件上行、模型/处理日志/属性历史/影子/告警触发和来源自动回收。不推断当前锁定状态为已恢复，不上报虚构passwordTrialNotice=0。仍待：键盘自身恢复时间、该告警确认/人工清除及再次发生、离线试错补报。下一片先核对试错告警确认与人工清除生命周期，不重复相同错误输入；恢复时间与再次发生需独立现场证据。未提交、未推送。


## 2026-10-22 TEST-R02 密码试错告警确认与人工清除

负责人明确授权本片只验证确认和人工清除，暂不重复错误密码输入；锁定恢复时间仍待验收。本片通过正常API操作上一片真实试错事故01a1626a-6ee0-7333-9a6e-3100d399a25d，写前校验设备、规则及ACTIVE/UNACKNOWLEDGED状态，分别使用最新version执行ack和clear，并独立GET读回验证。确认后为ACTIVE/ACKNOWLEDGED，确认人/时间已登记、未清除；人工清除后为CLEARED/ACKNOWLEDGED、clearReason=MANUAL，保留原确认人/时间。生命周期精确新增一条ACKNOWLEDGED和一条CLEARED，均记录操作人，未伪造成设备来源或AUTO_RECOVERY。

原passwordTrialLimit事件完整保留，影子passwordTrialNotice仍为1；该值是最近发生通知，不代表当前键盘锁定/解除状态。规则保持启用，未制造passwordTrialNotice=0。未再次输入错误密码、未发送设备命令、未复位或烧录；其余事故未操作。本片通过确认和人工清除平台生命周期，不延伸为键盘已恢复、再次触发或离线补报通过。

证据位于忽略目录 .private/at32-validation/password-trial-real-01/manual-lifecycle-01/：proof.json、before/after-ack/after-clear.json、ack/clear-response.json、events-before/after.json、shadow-before/after.json、original-event-after.json及rule-after.json。后续待验仍为键盘自身恢复时间、清除后新试错是否生成新的事故及离线试错补报；再次试错需独立现场安排，不复用此次确认/清除为新触发证据。未提交、未推送。


## 2026-10-22 TEST-R02 键盘恢复及试错告警再次发生

本片先由负责人只输入一次已有有效密码，确认实际开锁及随后回锁，证明上次暂时锁定后键盘现在已恢复；没有测到恢复瞬间，不能给出精确锁定恢复时长。随后只读核对实板固件、运行phase=4/error=0、锁控UTC、上一条告警CLEARED/MANUAL/ACKNOWLEDGED、同一专用规则启用且无通知绑定、该规则无活动事故，准备新的MQTT时间基线；没有新建规则、烧录、复位或下发设备命令。

负责人新一轮实际错误输入5次，报告“非法操作，已锁定”。北京时间15:17:44产生新的来源01a16279-15a7-7f9f-934a-685a9374ef7c，属性消息01a16279-15a8-7e57-a806-98a076b32e45包含passwordTrialNotice=1，passwordTrialLimit事件01a16279-15a8-7ee5-9224-574c799f2223/rawRecordType=13。正常API精确消息处理日志、完整属性历史窗口、事件详情/来源ID、模型1.1.0及影子均通过，属性和事件都收到PERSISTED业务回执。

同一规则精确新增一条事故01a16279-16b8-7026-9f43-e84edc74449e，状态ACTIVE/UNACKNOWLEDGED，无继承旧确认人或清除时间，ACTIVATED关联本次新属性ID及发生时间。旧事故01a1626a-6ee0-7333-9a6e-3100d399a25d独立GET与写前快照完全一致，保持CLEARED/MANUAL/ACKNOWLEDGED，没有复活或覆盖旧历史。新事故保持活动，未自动确认或清除，不伪造解除属性。

证据位于忽略目录 .private/at32-validation/password-trial-recurrence-01/：proof.json、recovery-observation.json、baseline.json、ready.json、trial-mqtt.json、business-proof.json、business-receipts.json、new-alarm-lifecycle.json、old-alarm-before/after.json、alarms-before/after.json及shadow.json。本片通过“键盘现在已恢复”和“清除后新发生创建新事故”；精确恢复时长、本轮锁定后再次恢复及离线试错补报仍未验。下一片可接离线试错补报，但须先等待键盘自行恢复，不能在仍锁定时继续累加错误输入。未提交、未推送。


## 2026-10-22 TEST-R02 离线试错保存、补报与联网恢复边界

**后续现场执行约定：负责人已多次确认仅拔插RJ45、不操作电源或J-Link，也会伴随锁具复位；本轮再次确认只动网线。将此作为已反复观察到的已知问题，不再每轮重复询问是否拔插12V/J-Link或按复位。** 后续同场景先读运行计时、RAM就绪和耐久页核对；只有出现新的接线/供电事实矛盾时才补问。触发关联已复现，不代表复位电气/软件根因已定位；不得靠重复人工确认维持流程。

本轮先由负责人使用已有有效密码，确认开锁成功、约5秒后回锁，证明键盘已自行恢复；精确恢复瞬间未测。在线基线phase=4/error=0，主队列2、溢出0、隔离归档9。随后仅拔RJ45；只读确认phase=3/error=0、运行计时持续增长、MQTT已停止上行。负责人在离线状态实际错误输入5次并暂时锁定，主队列2→3，新增来源01a16282-9651-7a79-8d3b-7c49d28d50ee，rawRecordType=13，模型1.1.0，可信发生时间北京时间15:28:07（UTC07:28:07）。拔网线期间先读到了带校验的耐久页与原始记录，记录原ID及发生时间，确认当时尚未上传MQTT，再提示回插网线。

**本轮自主网络恢复未通过。** 回插后运行计时由约360万毫秒回到约16万毫秒，phase=1，RAM连接配置和就绪标志为0，无法自行连接平台；不是等待较长时间就按通过处理。离线试错来源在此次复位前后entrySha256完全一致，未丢失。保存诊断与耐久页后，仅恢复原RAM连接配置及可信时间；不再复位、不烧录、不修改命令权限、不人工确认或删除队列。ram-recovery-01在读取追踪符号元数据时停止、尚未写RAM；修正读取字段后ram-recovery-02完成一次RAM置备。复位原因仍待定位，后续须单独修复并重验自主恢复。

恢复配置后，MQTT补报属性01a16282-9651-72f3-9e41-42e4101b7842及passwordTrialLimit事件01a16282-9651-7066-b230-806edd04ed74；消息ID均属于断网时保存的原来源，occurredAt仍为原UTC07:28:07，没有改写成重连时间。精确属性处理日志、完整发生时间窗口属性历史、事件详情/来源ID/原始状态、模型1.1.0及影子passwordTrialNotice=1均通过，属性与事件均收到PERSISTED。现有活动事故01a16279-16b8-7026-9f43-e84edc74449e保持ACTIVE/UNACKNOWLEDGED，同规则仅此一条活动事故，最近接收时间由UTC07:17:45.190推进至07:38:19.210；未重复创建或自动清除。

最终只读确认本次来源已自动回收：主队列3→2、溢出0，隔离归档9条原件不变；运行phase=4/error=0。仍有2条其他主队列来源，不声称队列已全空。本片通过范围为“离线耐久保存、意外复位后原件保留、宿主恢复RAM连接配置后的原ID/原时间补报、业务回执及自动回收”。完整的“网线回插后无需宿主协助自主补报”未通过，不能因平台最终收到而改写为全链路通过。

证据位于忽略目录 .private/at32-validation/password-trial-offline-01/：proof.json、offline-durable-proof.json、platform-replay-proof.json、execution-limitations.json、各stage的snapshot/queues/queue-pages、replay-mqtt.json、business-proof.json、event-detail.json、alarm-after.json、alarm-lifecycle-after.json、ram-recovery-02/provision.json及replay-reclaimed/。本轮设备指令未下发，未提交、未推送。


## 2026-10-23 网络复位与自主恢复只读核查

本片没有重新要求现场拔插RJ45，也没有复位、烧录或写RAM。依据已安装候选MAP核验目标后，读取当前运行状态、tl_retained_trace、tl_previous_boot及RAM配置就绪字。当前phase=1/error=0，运行计时87904ms，configReady=0，当前启动复位标志0x0C000000，上次保留区magic=0。10月22日离线试错复位后的已存追踪同样为0x0C000000；新一次启动不反推为新一次RJ45复现。

按原工程at32f4xx_rcc.h的RCC_FLAG_PINRST=0x7A、PORST=0x7B、SWRST=0x7C、IWDGRST=0x7D、WWDGRST=0x7E，对应CTRLSTS低5位索引分别为26..30。当前标志含PINRST/PORST，不含软件及两种看门狗复位标志。只能确认标志组合，不能据此唯一认定网口瞬态、适配器、接地或具体器件损坏。

源码和链接映射同时确认：tl_ram_config是普通.bss的700字节对象；main在ready非有效值时持续等待宿主置备，无持久连接配置加载分支。故“连接配置丢失后停在phase1”有明确软件路径；修复异常复位本身与实现复位后自主恢复是两个独立验收项。当前新上电/复位后的全量通信测试仍被配置等待阻塞，没有把只读核查记作重连通过。

证据：忽略目录.private/at32-validation/network-reset-readonly-20261023-01/proof.json及两个原始追踪文件；复核源码jagonzn_board_main.c和现有候选MAP。下一开发片应明确可恢复连接配置、可信时间重新建立及凭据保护的启动方案，完成回归并形成可审查固件候选；新候选仍须对应授权后烧录。不得把旧UTC直接当当前可信时间、把敏感连接配置无保护写入业务页，或让PC自动置备冒充固件自主恢复。未提交、未推送。


## 2026-10-23 DEV-BOOT 恢复配置与可信授时设计审查（未实现、未生成候选）

目标是复位后无宿主RAM置备也能恢复MQTT，同时维持凭据、TLS和历史来源保护。当前700字节tl_test_config混合身份/端点/CA、token与一次性UTC/entropy，不能原样持久化并重放。必须先拆分长效配置、每次启动随机状态、可信时钟三类。原命令默认允许策略不变，恢复状态机只控制网络连接前置，不能重新增加按功能资格拦截。

实施切片与验收顺序：

1. BOOT-CFG：独立版本化长效配置载荷，仅含端点、设备身份、CA、物模型绑定与凭据引用/受保护凭据。不得持久化ready、旧UTC、旧随机种子。采用双页代际、长度、完整性与最后提交标志；断电写入必须保留至少一个旧有效配置。候选布局须显式批准使用当前预留区，不能挤占0x08016000..0x08017000的归档/溢出、0x0801E800..0x0801F000元数据或末尾4KB来源/命令历史。复位恢复首先核版本、身份和完整性，不自动格式化损坏页。
2. BOOT-SECRET：目前未核实读保护/设备密钥保护能力，不能把UID派生密钥或固件内固定密钥称为凭据加密保护。须核实芯片既有保护状态和密钥供应方式，明确调试版与交付版边界；未授权时不修改读保护/选项字节，不把测试token明文散入候选、MAP、日志或Git。没有可验证保护方案前不执行持久凭据写入。
3. BOOT-TIME：每次复位重新建立可信UTC与新鲜随机种子。旧Flash时间、锁控心跳UTC只能作候选线索，不能直接作为证书时效验证依据。优先评估预置验证公钥的签名授时：请求含设备身份、全新挑战及协议版本，响应覆盖挑战、身份、UTC、有效期与签名；验证签名、挑战、往返上限及回退边界后才初始化常规TLS。普通NTP、忽略证书时间的TLS或未认证HTTP时间不能替代。该方案需要独立平台端点及签名密钥供应，当前并无已验收可调用端点，不能写成已具备。
4. BOOT-NET：启动状态分为读取配置、网络可用、取得可信时间、TLS、MQTT订阅就绪、原ID来源重放。等待失败有界退避并继续喂狗及采集锁控来源；不清队列、不虚报online、不由网络恢复触发开关锁。复位根因定位单列，不因增加自动重连而宣称已解决硬件复位。
5. BOOT-TEST：先验证配置页截断/坏校验/未知版本/身份错配/代际歧义/写中断；再验证签名错误、错设备、错挑战、旧响应重放、时间回退、超时、断网和重启后的随机新鲜性；最后核实际平台与实板原ID补报、业务回执和自动回收。对缺凭据或可信时间路径明确保持离线，不能以宿主自动置备通过。
6. BOOT-REVIEW：上述实现与回归完成后构建统一应用/布局候选，重新核资源、Boot ABI及存储迁移，生成新鲜双备份对应的实际目标摘要、回退范围与审查材料；取得该具体候选授权后才烧录。当前仅完成现状核对与设计登记，尚无新增实现/测试通过或候选摘要。

当前下一开发切片是BOOT-CFG的独立载荷及双页提交格式、故障注入回归，并同步核实BOOT-SECRET和BOOT-TIME依赖。不能把当前台架RAM配置复制到Flash当作完整修复。未烧录、未提交、未推送。


## 2026-10-23 BOOT-CFG 双页存储原语与宿主故障注入

新增jagonzn_config_store.c/h与config_store_vectors.c：独立read/erase/program端口，1024字节双页，版本、32位代际、32字节身份、最大960字节受保护封装、CRC32与最后提交字。更新只擦非活动页，主体读回一致后提交，旧有效页保留。相等/半圈代际歧义拒绝；新页损坏可回退旧有效页；非空未知版本/错误身份/损坏页不自动初始化，首次写入中断且无旧页需显式维护。IO、长度及缓冲区重叠均拒绝。CRC只检测损坏，不提供加密或认证；调用方须串行访问并验证封装，不能直接存旧UTC/entropy或RAM配置。

WSL gcc C99、Wall/Wextra/Werror及ASan/UBSan运行通过；Flash模拟逐字节单向编程，对擦除与编程共2049个中断边界逐个测试，旧页均原样保留，重载结果为旧配置或完整新配置。另覆盖坏数据回退、代际歧义、版本/身份错配、IO、长度及别名拒绝。证据.private/at32-validation/config-persistence-host-20261023-01/proof.json绑定源码摘要及final.stdout/stderr。一次独立重跑因WSL临时目录中的可执行文件已不存在而未运行，已保留原输出；最终改用忽略目录内的持久可执行文件，重新编译并运行通过。

本片完成独立存储原语，不绑定实板Flash地址、不接入启动、不持久化真实凭据；不是完整配置字段校验、凭据保护、可信授时或自主联网验收。尚无ARM候选或烧录摘要。下一片是长效配置封装及字段校验，落实密钥保护/授时依赖后再接入启动。未烧录、未提交、未推送。


## 2026-10-23 BOOT-CFG 长效配置封装与字段校验

新增jagonzn_long_config.c/h及long_config_vectors.c：固定768字节v1编解码，显式字节序，不持久化C结构体padding。字段包括TLS主机名、项目/设备/client身份、slot:凭据引用、模型版本、IPv4/端口、CA名称与P-256 CA公钥、签名授时P-256公钥；无token、UTC、ready、随机种子。该载荷大小可放入上片960字节容量，但尚未直接连接存储端口或启动路径。

校验拒绝空/未终止/非规范尾部文本、非法标识、DNS标签错误、空/环回/组播IPv4、零端口、越界或空信任锚、未知版本、非零保留字段和非规范模型版本（恰好三段0..65535且无前导零）。凭据字段只允许slot:引用，不接受直接token。两公钥必须经调用方提供的P-256点验证器；缺验证器失败关闭。当前没有生产密码库适配，不把04前缀或测试验证器当成完整曲线校验。解码只在全部验证后更新输出，编码拒绝与输入结构重叠。

WSL gcc C99/Wall/Wextra/Werror与ASan/UBSan运行通过：往返、全部768种截断、未知版本/保留位、非法凭据引用、地址/端口、无效点/缺验证器及模型版本拒绝；失败解码保持旧输出。初次编译因误导缩进警告停止，修正后最终回归通过。证据.private/at32-validation/long-config-host-20261023-01/proof.json及final.stdout/stderr绑定源码。测试点验证器仅为故障注入替身，未做真实密钥验证或签名授时验收。

当前仍未实现真实凭据槽解析/保护、生产P-256适配、签名授时端点及启动集成，不将字段校验等同于配置已认证。下一片先接生产曲线验证与受保护凭据解析接口并做拒绝路径回归，再推进签名授时及启动状态机。未使用真实秘密，未烧录、未提交、未推送。


## 2026-10-23 BOOT-SECRET 公钥生产实现及凭据解析接口

新增jagonzn_config_security.c/h及config_security_vectors.c。tl_config_p256_point接现有BearSSL br_ec_p256_m31真实实现，对未压缩P-256点做标量1乘法并核对规范编码结果；拒绝空指针/非04编码/无效曲线点，不再使用测试替身认定有效公钥。tl_config_resolve_credential先通过长效配置完整校验，再调用外置槽提供者，核对记录中的32字节身份绑定与完整slot:引用，要求64位十六进制token及终止符。提供者失败、缺失、身份/引用不符及无效token均清零输出；临时记录通过volatile擦除。重叠输出拒绝且不破坏输入。身份必须由调用方已认证配置上下文提供，本接口不凭字段相等建立信任。

WSL gcc C99/Wall/Wextra/Werror与新模块ASan/UBSan回归通过，链接真实预编译BearSSL库：标准P-256基点、零点/越界坐标/篡改点/错误编码拒绝，合成凭据成功、缺失、身份与槽名错配、非法/未终止/截短token、失败输出清零，以及无效配置不调用提供者。BearSSL库本身未在本轮重编译插桩，不能扩大为密码库全覆盖测试。证据.private/at32-validation/config-security-host-20261023-01/proof.json与stdout/stderr绑定新增源码、配置校验源码及实际链接库摘要。

本片完成真实曲线验证适配和有界凭据解析接口，不实现受保护槽存储，不读真实秘密，不把UID/固定密钥当安全存储，也不修改芯片读保护。尚未连接真实凭据提供者、签名授时服务、Flash配置页或启动状态机，未构建ARM统一候选。下一片是签名授时挑战/响应协议与真实验签及重放拒绝回归，并继续明确凭据槽的保护和供应机制。未烧录、未提交、未推送。


## 2026-10-23 BOOT-TIME 签名授时协议与真实验签回归

新增jagonzn_signed_time.c/h与signed_time_vectors.c，设备侧请求固定80字节TLTQ/v1（16字节头、32字节身份、32字节挑战）；响应固定160字节TLTR/v1（同身份与挑战、LE64毫秒UTC、LE32有效时长及保留位，最后64字节r||s签名）。签名覆盖前96字节，用真实BearSSL P-256/SHA-256验签；两种消息使用独立magic域分离，不改变TLS校验。时间输出只在全部校验成功后更新，成功即消费挑战。

拒绝截断/超长、未知版本/保留位、错身份/挑战、坏公钥/签名、低于可信时间下界、超出2100年上界、非法有效时长与超过900ms往返。32位运行计时以无符号差处理回绕。minimum_utc_ms必须由调用方可信来源提供，不能直接采用旧锁控UTC；初始2024年协议下界不是新鲜当前时间证明。nonce必须由每次启动重建的密码学随机源生成；接口只防最近一次nonce重复，不能替代随机源或证明跨启动nonce不重复。测试对已消费响应和新挑战下旧响应的拒绝，不扩大为未实现硬件随机源的跨启动重放资格。

接受时间估算为服务器UTC加往返一半，返回的参考时刻是传入ticks采样点；启动集成必须继续补计验签后耗时，不能把验签前时间当调用结束的当前时间。当前误差预算使用往返加100ms的服务时钟误差假设，此100ms须由后续服务端可信时钟实现和部署条件证明，尚未验收；超过900ms拒绝以保留1000ms总体预算。不能因宿主回归通过而宣称现场时钟误差已满足。

WSL gcc C99/Wall/Wextra/Werror及新代码ASan/UBSan宿主回归通过，链接实际BearSSL库：合成私钥标量1仅用于测试，真实签名/验签、全部160截断长度、签名篡改、重新签名的身份/挑战错配、时间回退、TTL、过期、计时回绕与新挑战重放拒绝。证据.private/at32-validation/signed-time-host-20261023-01/proof.json及stdout/stderr绑定源码与链接库。生产私钥不得使用测试标量。

本片未实现平台签名端点、生产密钥供应/轮换、设备可信随机源、网络收发和启动集成；未修改TLS时间验证、未写实板或真实秘密、尚无统一ARM候选。下一片须落实端点与签名密钥供应、设备新鲜挑战来源，接入有界启动状态机并覆盖服务不可达和签名错误时持续采集/保留队列；完整候选仍须审查授权后烧录。未提交、未推送。


## 2026-10-23 BOOT 连续推进：端点、加密存储、状态演进与启动联调

负责人要求连续执行，本轮未逐片询问确认，未写实板、未部署或提交。已连续完成以下软件实现，并执行最终199项SDK工具/宿主回归（35.428秒），其中9组真实C编译运行使用Wall/Wextra/Werror及新模块ASan/UBSan；链接的既有BearSSL库本身未重新插桩。证据集中登记于忽略目录.private/at32-validation/bootstrap-continuous-review-20261023-01/review.json，绑定本轮源码摘要及最后一轮bootstrap-security-regression证据目录。

- 台架签名端点：tools/signed_time_server.py提供/device/bootstrap/time，显式P-256密钥供应，精确80字节请求/160字节响应、无正文日志、no-store、连接读取超时、固定容量每来源限流表；拒绝时钟健康失败、越界及回退。CLI只监听127.0.0.1，依赖外部持续更新的时钟健康标志，不自动生成或使用测试私钥。工具依赖版本按本机实测登记在requirements-bootstrap.txt。4项Python端点测试含真实HTTP契约、验签、截断/保留位、时钟失败与限流。尚未作为Java平台公开接口部署，不能据此宣称实板可访问。
- 启动协调器：jagonzn_bootstrap.c/h按配置加载→网络可用→新鲜挑战→签名授时→凭据解析→TLS/MQTT初始化交接推进；错误退避3秒、授时等待900ms上限，每次poll保留采集回调。phase4仅代表交接，不作为online证据；ready必须把授时锚定到采样ticks并补计验签耗时。宿主测试覆盖配置/熵/网络/签名/凭据/交接失败、超时退避和采集持续执行，Python密码库随机生成的一次性测试签名由真实C/BearSSL接受，未保存测试私钥。
- 认证配置封装：jagonzn_config_envelope.c/h使用真实AES-256-GCM，固定836字节TLCE/v1，身份、版本和nonce作为认证头，768字节配置密文及128位认证标签。解密认证成功后才发布配置，错误不发布未认证明文，临时明文和密码库上下文清除。836个逐字节篡改位置、全部截断、错密钥/身份、零nonce拒绝均通过。密钥和唯一nonce由独立供应接口提供，封装本身不提供硬件密钥保护或跨启动nonce唯一性。
- 持久化加载适配器：jagonzn_boot_config.c/h将认证加密与既有双页存储接通，key_provider按身份供密钥，load接口可供启动协调器使用。错误密钥/认证失败阻止启动，不因认证失败偷偷回退成未认证配置。整条加密保存/读取路径同样覆盖2049个擦除/编程中断边界，旧页不变。初次测试因复用夹具的未使用变量被Werror拒绝，修正后完整通过，失败证据保留。
- 秘密状态演进：jagonzn_entropy_state.c/h通过真实HMAC-SHA256按独立域派生下一秘密状态和输出材料，比较旧值原子提交成功后才输出，可为启动DRBG提供种子。1001次演进、读失败、提交前失败、提交后报错及零种子拒绝通过；失败不输出材料。这不是物理熵采集，首次256位随机种子、状态认证加密、防未授权回滚和原子存储仍是必需前提，未用UID/时钟/固定Flash种子冒充熵。原工程库未找到可直接使用的随机外设驱动，不推论芯片绝对不存在相关能力。
- 配置v2及HTTP：联调发现缺独立授时端口，长效配置现在为v2/768字节，新增非零time_port，MQTT端口与授时端口分离，旧v1拒绝，尚无实板写入需迁移。jagonzn_time_http.c/h生成固定路径与80字节挑战的HTTP请求，解析最多512字节响应；覆盖碎片输入、精确160字节消息体、错误状态码、重复长度、chunked、额外尾部和超长头拒绝。新的HTTP端口尚未绑定CH395物理传输。

设备官方资料确认AT32F415具有sLib及ERTC/备份寄存器，但不等于当前板已启用相应保护或具备可信授时，不能自动改选项字节/读保护。参考[官方产品页](https://www.arterychip.com/en/product/AT32F415.jsp)和[官方数据手册V2.02](https://www.arterychip.com/download/DS/DS_AT32F415_V2.02_EN.pdf)。本轮未更改保护状态。

当前阻塞收口：板级受保护密钥/凭据/演进种子存储与防回滚、可信首次种子供应、时钟健康监测及100ms误差证明、配置/秘密状态独立Flash布局、CH395授时传输尚未落实。后续从Keil注册表定位ARMCC_506u6_b750，9个新增模块均以Cortex-M4/Thumb/C99交叉编译成功；证据bootstrap-arm-components-20261023-01/proof.json绑定源码和对象摘要。没有链接完整固件，不声称统一候选通过。现有jagonzn_board_main仍保留原RAM置备启动，不能将独立协调器宿主通过写成已接实板。下一阶段需落实上述板级供应和端口，统一构建后再审查、授权烧录；不通过宿主自动置备伪造自主恢复，不停用TLS或命令功能，不写真实秘密、历史页或保护字节。未提交、未推送。


连续推进补充：ARM交叉编译已完成，编译器位于本机Keil注册表路径的ARMCC_506u6_b750/bin；9模块全部exit=0，未关闭任何功能或校验。剩余阻塞集中为真实板级密钥/种子/凭据供应及防回滚存储、时钟健康来源、Flash布局端口与CH395授时收发接线，而不是继续重复人工功能测试。以上需要完成板级实现及统一候选审查，当前未申请或执行烧录，也未将旧固件的实物通过继承给新模块。


## 2026-10-23 BOOT 板级配置Flash端口及客户端启动交接

本轮继续执行两个接入切片，未要求现场重复操作。新增jagonzn_config_flash.c/h，对接原工程AT32 FLASH_ErasePage/FLASH_ProgramHalfWord，候选配置区固定0x08017000和0x08017400两页（结束0x08017800），位于原布局预留区，不改既有归档/溢出、元数据及末尾4KB业务来源/命令页。端口拒绝越界页号、跨页读写、非半字对齐写入，擦写前后/循环中喂狗，写后锁Flash；初始化只读时拒绝擦写，显式写端口仅用于后续获准配置安装，未对业务命令增加资格限制。该地址仍是待候选审查的分配，本轮没有写实板或迁移现有数据。

宿主以同一端口源码的Flash后端替身执行白名单/只读/边界/对齐/看门狗及2049个擦除/编程中断点，旧有效页完整保持；不是只测试一个复制出来的存储算法。生产分支按真实AT32F415CBT7宏和原芯片库ARMCC交叉编译成功。首次尝试误用不完整型号宏，被芯片头拒绝；修正为完整CBT7后零错误通过，compile.log保留失败，final-compile.log为实际通过。

新增jagonzn_boot_client.c/h，将已认证长效配置、有效64位十六进制token、新鲜随机材料及已验证UTC锚点转换为现有700字节tl_test_config/v2。补计从授时采样ticks到now_tick的耗时，超过剩余1000ms误差预算即拒绝，支持32位ticks回绕。后续tl_client_init必须使用同一now_tick锚点，不能在较晚时刻换ticks而丢失中间耗时。输出ready保持0，不提前发布半配置；失败不覆盖旧输出，临时含秘密结构volatile清除，输出与输入重叠拒绝。未生成旧时间或固定熵，不从credential_ref伪造token，也未修改现有全局RAM配置。

新增回归覆盖配置转换、零ready、经补偿毫秒时间、回绕、过期锚点、非法token及空随机材料；该模块同样通过Cortex-M4 ARMCC编译。最终201项SDK工具/宿主回归通过（36.838秒，11组真实C测试，含新代码ASan/UBSan）；证据.private/at32-validation/config-flash-port-20261023-01/slice-review.json绑定源码摘要、ARM对象和最后一轮C证据目录。全部通过仅覆盖软件端口与适配，不继承为实板自主恢复通过。

本轮未改jagonzn_board_main、未接通CH395授时物理交换或受保护秘密供应、未发布最终ready，尚无新的统一固件候选。下一片继续CH395授时收发及启动状态机接线；秘密状态防回滚/保护、时钟健康服务和最终安装布局仍需一并落实。未烧录、未提交、未推送。


## 2026-10-23 BOOT 连续推进：CH395授时收发与启动会话绑定

新增jagonzn_time_ch395.c/h，启动阶段独占socket1并使用独立授时端口，仅在调用方确认socket0已关闭后操作共享CH395缓冲区。建立TCP→发送有界HTTP请求一次→增量接收及解析160字节响应，失败/成功均关闭socket1；900ms上限、PHY断开、驱动故障、socket超时/断开、接收溢出或挑战变化均拒绝。后续尝试轮换49152..65535源端口。该模块不调用socket0、不复位MCU/CH395、不清来源/命令页；缓冲区在MQTT接管前归还。实际DHCP/网络事件由唯一板级网络所有者继续驱动，不能同时让旧MQTT轮询消费socket1事件。

新增jagonzn_startup_session.c/h，将认证配置加载、秘密状态演进、新挑战、CH395 HTTP、真实签名授时、凭据解析、第二份新鲜DRBG材料及700字节客户端配置串成启动会话。仍需应用提供真实采集、网络就绪/socket0所有权、受保护凭据和最终模型/特性发布端口；这里没有提供固定秘密或把生产提供者替换成测试实现。保留独立poll时刻，不复用协调器退避时间字段。外层超时可能先于交换回调发生，已补取消路径关闭socket1，避免泄漏到后续MQTT。新会话初始化清除旧prepared配置；发布失败清除临时准备的秘密，交接成功后不重复发布。

测试使用真实Python密码库临时密钥签名，C侧依次经过实际配置认证解密/双页读取、实际HMAC种子演进、CH395驱动源码配合寄存器命令替身、实际HTTP解析/验签/凭据校验和配置转换；最终publish为测试回调，不声称实际TLS/MQTT握手已覆盖。测试密钥未写入源码或实板，未存私钥。覆盖碎片响应、900ms等待、挑战变化、PHY/驱动/socket故障、512字节接收上限、socket0所有权拒绝、外层超时关闭socket1、3秒退避不被当前tick覆盖，以及采集持续推进。

最终203项SDK工具/宿主回归通过（33.535秒，13组真实C编译/运行）；新增build_bootstrap_components.py按明确ARMCC、固定基线和BearSSL目录构建全13模块，实际Cortex-M4/Thumb/C99全部exit=0。不连接探针、不烧录、不链接完整固件，输出只允许新的忽略验证目录，保留失败和已有审查材料。证据.private/at32-validation/startup-ch395-20261023-01/review.json、all-arm-components/proof.json与最后一轮bootstrap-security-regression目录，绑定源码/对象/头文件摘要。文档门禁另行执行，不继承为正式交付或CI资格。

剩余板级闭环仍未完成：board_main唯一网络所有者的DHCP/事件循环接线、配置/秘密供应的真实实例、受保护状态防回滚、生产时钟健康监测、最终ready发布及完整ARM布局/运行峰值。现有board_main未改，当前没有新可烧录固件，不能把测试publish或受保护存储替身说成实板自主恢复。继续开发这些具体接线后才生成统一候选和实际目标审查材料；未经对应授权不烧录，不改保护字节。不提交、不推送。


## 2026-10-23 BOOT 启动交接时钟修正及早期采集审计

修复jagonzn_startup_session的真实耗时遗漏：此前ready在验签、凭据解析和第二次秘密状态提交之后，仍将同一个poll采样tick作为当前时间传入prepare，导致age恒为0。现在应用端必须提供current_tick单调时钟回调，完成这些操作后重新采样；prepare补计elapsed并校验总误差预算，publish接收新的同一UTC锚点。实际客户端初始化必须沿用该锚点，不能拿稍后的当前tick覆盖。若耗时超预算，退避、关闭授时socket且不发布ready；不重用已消费挑战。

新增实际启动链测试注入凭据20ms及状态提交10ms，验证发布锚点与UTC毫秒一起推进30ms；再注入凭据1000ms，验证拒绝交接、ready仍为0、无第二次发布及socket关闭。13组真实C/ASan/UBSan测试通过；完整203项回归通过（31.401秒），13模块ARM交叉编译通过。证据.private/at32-validation/startup-anchor-20261023-01/arm/proof.json及本轮bootstrap-security-regression目录。首次ARM入口因输出父目录不存在失败，建立新证据父目录后重跑通过，未覆盖旧证据。不将组件编译等同于完整链接。

启动集成新增明确缺口：board_main的capture_uart在lock_runtime.initialized之前只解析并累计统计，不调用耐久运行时；runtime_start又依赖客户端的token摘要、DRBG及带时间来源ID。因此“协调器每次poll调用collect”只证明采集回调执行，不能证明取得可信时间之前的防拆等报警已保存。此前组件测试中的采集持续执行不扩大为实板早期耐久采集通过。

接入顺序约束：先落实无需MQTT就绪的来源身份/耐久采集初始化，明确未校时来源的发生时间语义及后续去重；再接DHCP提前启动与唯一网络事件所有者；最后接客户端和socket缓冲区交接。不得用RAM有限缓冲冒充无限断网耐久保存，不得用不可信UTC伪造原发生时间，不得复用旧来源页或隔离原件空间。真实受保护凭据/演进状态供应、生产时钟健康来源及全量RAM/Flash链接仍未完成，board_main尚未改为自主启动。本轮未读写探针、未烧录、未提交、未推送。


## 2026-10-23 BOOT 早期来源耐久暂存与交付边界

新增jagonzn_early_store.c/h：不依赖MQTT、客户端DRBG、token摘要或可信UTC的早期发生来源FIFO。复用双页提交原语但使用独立存储端口及身份域；该身份域须绑定设备与模型，不能传配置页/历史业务页。固定载荷944字节，29条容量，每条保存64位持久序号、原始16字节来源、字段有效位及门态/防拆类别。空队列亦保留下一序号，删除全部记录和复位均不重新从1编号；到序号上限拒绝。满载返回TL_EARLY_FULL，保留已有记录，不宣称有限Flash能无限接收。CRC检测损坏不等于抗恶意篡改认证。

新增tl_early_frame，将发生心跳转换为原始来源再耐久提交：防拆、试错及原协议支持的发生类型均走相同入口，无发生心跳和命令ACK不挤占队列，未知原始UTC保持原值，不用启动/补报时刻伪造发生时间。未校时来源仍需未知时间处理合同，不能直接当可信来源发布。

新增tl_early_drain_one：下游返回1且明确已按完整身份域+序号幂等耐久保存，才确认删除FIFO首条；背压或失败保留。下游提交后、本地删除断电会以相同身份域和序号再次交付。宿主幂等接收夹具验证重复转交不重复执行业务，但现有tl_lock_outbox_push_reliable尚未实现该导入合同，不能把此夹具视为真实业务队列已接通；需冻结来源/messageId并完成实际队列幂等导入与再次断电测试。普通内容去重不能自动替代该合同。

板级Flash端口新增显式tl_early_flash_init，候选两页0x08017800..0x08018000，与配置候选0x08017000..0x08017800及既有八页业务区分离。只接受两个固定分区基址，默认只读、页号/长度/半字对齐约束和喂狗保留；越界或篡改为业务页地址拒绝。地址分配仅为离线候选，未核新鲜整片空闲用途、未生成实际迁移授权，不执行擦写。

实际验证：204项完整回归通过（31.286秒），14组真实C编译/运行；早期暂存覆盖4098个追加/确认擦写中断点、复位序号、未知UTC防拆、ACK跳过、满载不覆盖、CRC拒绝、身份隔离及下游已提交/本地未确认重复交付。首次新C编译因同一行if触发Werror失败，拆行后通过；失败证据保留。14模块真实ARM交叉编译通过。审查.private/at32-validation/startup-early-store-20261023-01/review.json及arm/proof.json，不是完整固件链接或实板验收。

尚未将board_main切换到该暂存路径或自主联网：必须先完成真实下游幂等导入、独立页所有权及初始化策略、资源生命周期共享，继续落实受保护凭据/种子提供者和时钟健康来源，之后接提前DHCP、单一网络事件所有者及最终客户端交接。不因已有独立组件就宣称启动报警不会丢失或自主恢复已修复。本轮未读写探针、未烧录、未提交、未推送。


## 2026-10-23 BOOT 按身份域及序号导入、板级自主启动接线

已补齐此前真实业务队列导入缺口：新增jagonzn_early_import.c/h，身份域由设备身份密钥摘要及当前模型按SHA-256域隔离派生，未绑定身份摘要拒绝。每条早期来源先在双页中冻结48位UUID导入时间；按域、64位持久序号及四个ID的序号派生来源ID和三个消息ID，设置UUIDv7格式。该时间仅是ID排序用的首次导入时间，不是原发生时间。后续重试不采纳新时间替换已冻结值，原16字节来源不变；导入时间写失败不向下游转交。

新增tl_lock_outbox_import_early进入真实outbox隔离双页：冻结ID已存在且内容/模型归属相同返回已耐久接收，来源ID相同但原字节、消息ID或字段冲突则拒绝；不同持久序号即使原字节相同亦保留独立来源，不被旧内容去重吞掉。保留未知门态标记，防拆专用位及原有页格式不变；混合模型显式选择当前模型槽。早期来源全部走隔离区，不扩大对未校时原始UTC的信任，不因取得网络时间就重写早期发生时间。隔离区满时保持早期记录并背压，不挤占正常发送槽或删除旧隔离原件。CRC仍只作损坏检测，不提供攻击者篡改防护。

实测真实outbox而非接收替身：覆盖2049个目标写入中断点及2049个早期删除中断点，共4098个；恢复后原始字节和四个ID完全相同，目标仅一条，源只在目标确认后回收；包括目标已提交而本地确认失败的跨复位恢复。另验证同ID消息冲突、不同序号独立保存、隔离满载背压、错身份不删源。首次夹具编译因两个存储接口的write参数类型不匹配被Werror拒绝，增加显式适配后通过，未用函数指针强转隐藏错误。故障测试先建立有效空目标页；首次初始化本身中断且无有效旧页仍拒绝自动擦除，必须由安装/迁移流程恢复。

jagonzn_board_main新增显式TL_AUTONOMOUS_BOOT分支及jagonzn_board_boot.h真实供应合同：供应早期独占存储、认证配置、受保护凭据/演进状态和生命周期有效的会话内存；不会提供固定密钥/种子或PC RAM默认替身。启动先关socket0、开启DHCP；主循环作为全局网络事件唯一消费者，拒绝未初始化客户端前的socket0连接，授时模块独占socket1。网络驱动故障按5秒退避重初始化，材料供应失败按3秒重试，持续喂狗和UART采集；材料供应尚不可用、早期区未成功打开前的记录不能声称耐久保证。运行时未就绪的发生帧走早期保存，失败/满载记录诊断错误；可信授时交接核对模型/特性并使用同一UTC锚点初始化客户端，运行时就绪后逐条幂等导入隔离区。供应者必须证明早期身份域和实际运行时匹配，模型改变不自动改写旧域。

build_test_candidate.py新增--boot-provider：只有显式提供真实板级供应C实现并绑定布局3 Boot才启用自主分支，同时纳入全部启动模块；缺少实际供应实现不能默默生成伪自主恢复固件。现有默认构建不启用该宏。真正的受保护凭据/种子供应、防回滚、时钟健康监测、候选页所有权与统一RAM/Flash链接仍未完成，本轮不创造真实密钥或使用合成供应者来冒充完成。

最终205项工具/宿主回归通过（37.314秒，15组真实启动C回归）；另运行完整test_host.py，实际TLS、命令、UART、运行时、单来源持久队列一致性及跨密码库封装回归通过（host-final/host-receipt.json passed=true）。15模块ARM编译通过；board_main旧分支和自主布局3分支、修改后的outbox分别ARM编译成功。证据.private/at32-validation/early-import-boot-20261023-01/review.json、arm-final/proof.json、board-final/proof.json及host-final/host-receipt.json。未链接完整自主固件，未实板验收，未读写探针、未烧录、未提交、未推送。

下一真实候选前置：落实真实受保护材料与健康授时供应，审核安装时配置/早期区的独占及有效空页初始化，完成全量链接与栈/内存生命周期验证。之后生成实际迁移摘要，经对应授权烧录，复验RJ45复位后的自主联网及早期记录保留。未知时间来源何时能够解除隔离仍须独立事实依据，不能用导入时间自动替换而宣称报警补报成功。


## 2026-10-23 BOOT 真实保护状态、实时授时健康来源及完整链接核查

本轮对“真实受保护凭据/种子供应”先核实物事实，未用接口或合成材料冒充实现。使用既有测试板VTref例外（本次探针3.730V），只读Flash控制器UOB(0x4002201C)、SLIB_CDR0(0x40022074)、SLIB_CDR1(0x40022078)，地址及位含义逐项对照冻结芯片头文件/驱动。读回UOB=0x03FFFFFC、SLIB_CDR0=0、SLIB_CDR1=0；读保护位未置位、主Flash sLib未启用。未读凭据/种子、未halt/reset、未写RAM/Flash或保护字节。证据.private/at32-validation/protected-bootstrap-20261023-01/protection-state.json。结论只代表本次所连测试板，不能推论其他板。

[官方AT32F415资料](https://www.arterychip.com/file/download/2002)及冻结驱动确认有sLib能力，但能力不等于当前已保护或已有可信根。当前没有可直接使用的板上受保护凭据/种子供应者，本轮没有实现真实供应，也没有把普通Flash、UID派生值、固定固件密钥或受保护存储替身标为真实保护。若采用片内方案，仍须设计并实现sLib可执行封装及供应ABI、独立加密状态页、首次高熵材料供应、未授权回滚威胁边界及安装/恢复策略，再把保护设置与实际整片候选共同审查；不能直接翻保护位声称方案完成。

授时新增windows_time_health.py，读取本机w32tm /query /status /verbose的实时状态，而非主动刷新“健康文件”。显式来源白名单，检查Leap、层次、同步状态、最近错误、同步年龄；按根延迟一半+根离散度+绝对相位偏移+查询耗时+100ppm保守漂移预算计算运行误差界限，超过100ms或同步超过120秒拒绝。支持严格中英文标签，缺字段/重复字段/负界限/非有限值/来源不符/查询失败均拒绝；每次查询有0.5秒上限，失败不沿用之前的成功。signed_time_server新增--windows-time-source入口，与旧外部marker方式互斥，不自动启动签名端点或产生签名私钥。此为受信本机操作系统/同步配置前提下的运行健康检查，不是对NTP源的密码学认证，也不单独证明绝对UTC误差；生产来源可信性和部署证明仍不可省略。

本机实时结果不合格：Windows Time使用time.windows.com,0x9，虽报告同步，根离散度3.8745079秒，距最近成功同步约10713秒；健康检查估计总界限约5026.36ms，返回stale-sync且healthy=false。证据clock-health.json。未伪造健康marker、未降低误差预算，也未修改系统时间或同步配置。新增6项测试覆盖界限计算、过期/超误差、错误状态/来源、中文、查询失败及健康失败禁止签名。

已真正执行全量自主启动编译/链接，不再只给模块对象结果。build_test_candidate新增--autonomous-link-audit：显式布局3、启用完整自主分支和全部启动组件、不注入真实供应替身，永不生成BIN/HEX。首次构建发现跨模块编译未带芯片头目录，补齐includes；再次发现包含CMSIS汇编内联的板级Flash/CH395单元参加multifile导致重复符号，将这些硬件单元与真实供应单元独立编译，其余优化和校验不变。前两轮失败证据保留。

第三轮305个编译单元/组合项全部exit=0，实际armlink失败仅报告L6218E Undefined symbol tl_board_boot_materials。该符号对应尚不存在的真实受保护材料供应实现；未加入返回成功/失败的空实现、固定秘密或合成提供者去绕过链接。因符号未解决，链接器尚不能给完整布局/资源/栈结论，不宣称容量合格或完整链接成功。证据full-link-audit-03/build-receipt.json及link.log，notFlashable=true，realBoardProviderSupplied=false。

最终211项工具/宿主回归通过（42.181秒）。本片真实完成实时健康检查实现、当前硬件保护状态取证和全量链接阻塞定位；真实凭据/种子供应、生产健康时钟达标和完整链接仍未完成，统一见protected-bootstrap-20261023-01/review.json。下一步仍需实际实现和审查片内保护供应/安装方案及解决真实时钟来源，不能把这次核查重新登记为自主恢复验收。未烧录、未提交、未推送。

### 片内供应实现、安装封装及重新链接结果

以下更新前述“真实供应未实现、完整链接未成功”的状态；健康时钟与硬件安装仍未通过。证据统一位于 `.private/at32-validation/slib-supply-20261023-01/`。

| 工作项 | 当前结果及证据边界 |
| --- | --- |
| 片内材料供应 | 新增 `jagonzn_slib_material` 和真实 `jagonzn_board_protected_boot`。直接检查实际UOB读保护、sLib状态及115/116/116页范围；从固定地址读取v2工厂材料，验证身份、凭据槽、令牌、策略、长度及CRC，再供应配置密钥和凭据。保护或材料缺失即拒绝，不用固定密钥或UID派生秘密，不自动初始化空材料。当前实板保护未启用，不能直接运行此候选而宣称自主联网通过。 |
| 演进种子及计数 | 新增 `jagonzn_seed_store` / `jagonzn_seed_counter`，AES-256-GCM密文配独立HMAC派生密钥；先消耗单调半字计数，再提交种子密文，提交及回读成功后才输出。断电可向前演进恢复，差距超过8次拒绝，密文页回滚不重复旧输出。真实C测试覆盖2049个写入中断点、部分半字写、回滚、空状态、计数孔洞及耗尽。 |
| 安装材料 | `slib_install_plan.py`生成绑定实际候选的非执行安装计划；真实凭据、随机根密钥、初始种子及签名私钥仅存DPAPI封装，未写明文秘密文件。`factory-install-01/escrow-verification.json`证明解封回读、全部分区摘要及签名公钥匹配。锁控UTC偏移480分钟沿用既有 `qualification-basis.json` 的台架协议依据，非从PC时区猜测。公开配置字段验证与C端标识、DNS、版本、IP、端口及公钥合同对齐。 |
| 安装互操作 | Python生成的配置密文由真实C `tl_boot_config_load`解密、验证并取得凭据；Python初始种子封装与C编码逐字节相同；早期来源安装页由C端按实际身份域打开。测试材料为合成输入，真实材料只做RAM内DPAPI回读。 |
| 全量重新链接 | `full-provider-link-06/build-receipt.json`：真实供应者已链接，BIN/HEX/AXF一致；应用81904/81920字节，静态RAM32672/32768字节（包含8192字节分配栈）。应用SHA256为 `514caeb689828af1e369ebbbce3588c732cba8b25bcc2fdf8b9e921fdd91c078`。只余16字节ROM，不能据此放行后续新增代码。调用图3848字节加未知循环/函数指针，尚无实板运行峰值证明。 |
| 生命周期及回归 | 启动会话与种子工作区在TLS初始化前复用TLS存储；交接后禁止再次取得启动工作区，拒绝配置别名覆盖。早期FIFO保持29条及原格式，约2KB快照改为单次操作栈使用。实际客户端TLS/业务回执/命令/上下行宿主回归通过（`host-workspace-regression/host-receipt.json`）；225项工具/C/ASan/UBSan回归通过（`final-regression.log`，37.530秒）。全量链接前失败目录保留；没有扩大内存限额或关闭校验。 |

候选布局：配置双页 `0x08017000..0x08017800`，早期FIFO双页 `0x08017800..0x08018000`，种子密文双页 `0x08018000..0x08018800`，单调计数四页 `0x08018800..0x08019800`，sLib指令保留页 `0x0801CC00..0x0801D000`、材料页 `0x0801D000..0x0801D400`，均避开末尾八页业务区。计数2048个一次性半字，按每次成功启动两份材料计最多约1024次启动；失败挑战重试亦可能消耗，实际寿命更短。运行时不擦计数，耗尽须换根并重新置备；不能把它表述为无限启动或量产寿命已验收。

保护威胁边界：sLib材料允许应用D-Code读取，配合读保护阻止外部调试读取，不提供安全元件或安全启动能力，不能抵抗恶意特权固件整体重写Flash。工厂材料CRC仅检测损坏，不是签名。安装计划目前指令保留页为空，必须先核定芯片对此布局的保护行为。须新鲜双备份与原保护字节快照、非空页迁移、写后校验，再按厂商要求先启sLib后启读保护；恢复涉及擦除及加密托管材料。尚未生成绑定新鲜整片备份的可执行迁移目标，未安装、未启保护，不能拿旧烧录授权实施。

### 可信时钟来源的实际验证与剩余阻塞

新增固定公钥官方Roughtime客户端及 `roughtime_clock.py`，依赖冻结为Cloudflare官方 `v0.0.0-20260428204837-75645289794c`；验证签名、挑战和半径，以单调时钟推进UTC，查询失败、超100ms预算、过期或非有限值均拒绝。早期请求无回复；最终使用重新构建、摘要绑定的官方客户端取得有效签名回复，但服务器声明半径1000ms、实际查询约260ms，仍不满足100ms预算。`roughtime-live.json`保留原始公开测量；不把签名正确等同于精度达标，不用PC墙钟回退。公钥和服务地址依据[Cloudflare使用文档](https://developers.cloudflare.com/time-services/roughtime/usage/)，密钥轮换后须重新审查。

进一步以私有目录解包的Ubuntu chrony 4.5测试NTS，没有安装系统服务，也没有调整Windows/WSL系统时钟；`-Q`仅测量、`-x`仅维护虚拟时钟，语义见[chronyd官方文档](https://chrony-project.org/doc/4.5/chronyd.html)。Netnod及Ubuntu来源实际NTP回包均显示 `Authenticated: Yes`、认证模式NTS；Cloudflare目前只有TLS可达，未取得认证NTP测量。Netnod稳定后根延迟约230ms、根离散度约7.9ms，Ubuntu测量peer delay约218ms，保守误差均超过100ms。认证通过不等于精度达标，不能因实测偏差仅几十毫秒就放行。

新增 `chrony_clock.py` 与签名服务 `--chrony-client`入口，必须在chronyd所在Linux环境、使用审查摘要绑定的chronyc及私有Unix套接字；核对来源一致、NTS模式、认证标记、同步状态、年龄、根延迟/离散度/偏移/漂移及查询耗时，拒绝来源切换、墙钟跳变及普通NTP回退。每个查询有界，锚点最多2秒；实际 `nts-clock-health.json` 为 `healthy=false / clock-error-budget`。签名服务拒签，不伪造marker、不修改100ms合同。字段语义依据[chronyc官方文档](https://chrony-project.org/doc/4.5/chronyc.html)。

实际加载DPAPI中的本次工厂签名私钥，在临时回环HTTP端点提交一条真实随机挑战，实时调用Roughtime健康适配器；返回503且未签发授时回复，随后关闭端点。证据 `signed-time-live-refusal.json`。此为超预算拒签的真实服务链路验证，不是健康授时/实板启动通过。

下一片按顺序处理：取得误差达标且可持续监测的认证时钟，并核定签名服务部署/密钥交付；确认sLib布局保护语义、计数寿命及运行栈界限；只读新鲜整片双备份并生成实际迁移审查；获得对应安装/保护授权后，才做断电/RJ45复位自主联网及早期报警补报实板验收。本轮供应代码、加密安装材料及完整链接已完成，**可信时钟达标和整套自主恢复仍未完成**。未烧录、未修改保护位、未提交、未推送。

### NTS双来源授时服务回归与运行验证（2026-10-26）

本条接续并更新上文时钟来源的状态，保留Roughtime/chrony超预算的原始失败，不再将它们当作唯一可用路线。原生客户端冻结使用Meta官方 `github.com/facebook/time@v0.0.0-20261022180027-c14644818e2a`，模块和依赖摘要核验通过；NTS-KE保留TLS主机名/证书验证，UDP回复须通过认证及原请求关联、版本/模式/同步状态和时间区间校验。源代码位于 `tools/nts_probe/`，源码、依赖及本轮二进制摘要冻结在 `.private/at32-validation/time-service-regression-20261026-01/source-binding.json`。

`native_nts_clock.py`只接受Cloudflare和Meta两家明确来源，使用共享OS单调时钟交接。每条认证测量按网络往返、服务器处理耗时、根延迟/根离散度及精度形成误差区间，随后取仍有效区间的交集，不取平均、不将单次延迟直接当误差。按100ppm扩大持有期间的漂移界限，另计整数毫秒输出误差；至少两家来源、样本不超过120秒且总界限严格小于100ms才允许签名。来源声明自身正确及本机单调时钟漂移上限仍是信任假设，不宣称NTS能证明服务器绝对UTC正确或抵抗所有授时机构同时错误。区间矛盾锁定拒签，无普通NTP/本机墙钟回退。

初始探测最多8次、1秒退避；其后每32秒交替探测，每家约64秒一次，单次子进程上限3秒。初始未形成双来源时服务返回503，后续探测仍可恢复。探测失败可以在仍合格的历史区间内有界保持授时，不能无限沿用旧成功；来源过期或预算耗尽即503。签名端点为 `signed_time_server.py --key-dpapi <封存私钥> --native-nts-probe <冻结探测器> --native-nts-probe-sha256 <摘要> --port <本机端口>`；只绑定回环，私钥在RAM解析、不导出PEM、不调整系统时间。端点没有据此部署为公网或实板可达服务。

新增回归覆盖：双来源区间交集、单一来源重复不达标、矛盾后持续拒签、非有限值/未知来源/错误JSON/错来源/探测超时、120秒过期、漂移及整数毫秒预算、周期刷新替换过期样本、摘要校验前禁止启动未知程序、探测失败的有界退避，以及HTTP正常→过期503→新来源恢复→矛盾503。实际修复两处运行边界：探测器摘要不符即使曾健康也立即拒签；HTTP绑定失败也关闭后台采样线程。最终239项工具及真实C/ASan/UBSan回归通过（38.091秒，`python-regression-final.log`）。

本轮Go探测器自身测试、模块完整性核验、上游NTS报文认证测试及上游NTS-KE客户端专项通过。额外运行包含未使用上游服务端的整套测试时，`TestServerCompliant128GCMExport`触及40秒全局上限；该整套结果保留为未通过，不通过修改依赖或延长业务网络超时掩盖。首次默认模块代理等待55秒的失败亦保留；后续只为该验证进程显式设置HTTPS代理取得依赖，没有修改用户全局Go配置。回执分别为 `go-test.log`、`go-verify.log`、`go-upstream-client.log`、`go-upstream-test-final.log` 及超时记录。

真实运行分窗口验收，不能将分开的窗口冒充连续长稳：正常周期窗口82.28秒，两家均有成功的后续刷新，16次回环HTTP均200、签名及身份/挑战匹配，所记录总界限最高85.34ms。首轮脚本因固定要求6次成功而在已有5次成功及两家刷新时误判，原失败保留；`periodic-refresh-proof.json`按原查询时序、来源及HTTP回执重新核定，仅认领正常刷新这一子项。第二窗口的真实探测超时单独保留在 `live-final/`，不写成全部外部请求成功或放宽双来源要求。

中断窗口128.82秒完成：只令该测试实例的后续探测失败，不修改系统防火墙或制造认证时间；先在真实有效期内继续有界持有，随后实际等待样本过期，HTTP返回503。恢复真实NTS探测后重新取得双来源，HTTP200、验签及身份/挑战匹配，总界限77.07ms。窗口共27次HTTP请求及13次探测调用，结果见 `outage-verified/live-proof.json`，其中故障注入调用不冒充已发往公网的请求。真实响应由当前固件的C验签实现在ASan/UBSan宿主执行接受，重放及签名篡改拒绝；这是C互操作，未在芯片上执行。`cleanup.json`确认采样线程及临时回环HTTP端点均已关闭。

服务本机回归与上述有界运行子项通过，审查汇总为本目录 `review.json`；不是长期可用性或公网部署通过。上述服务回归不更改已链接应用，也不继承为读保护安装、自主冷启动或RJ45复位自主补报验收；这几项仍须新鲜实板备份、对应安装审查及后续硬件测试。本轮不连接J-Link、不烧录、不修改保护位、不提交、不推送。

### SWD恢复、新鲜双备份及实际保护安装审查（2026-10-26）

本轮授权仅为恢复只读连接、备份及形成审查。首次1000kHz、100kHz均能识别J-Link但不能连接MCU；负责人检查并恢复SWD排线后连接恢复。后续一次寄存器多值回执解析失败，在实际备份前停止；改用独立地址读取，未改变电压策略、连接模式或目标程序。原失败目录保留，不使用复位、解锁或擦除建立连接。

`protected-install-review-20261026-01/read-final/`取得两份新鲜131072字节原始整片读回，逐字节一致，SHA256为 `661cffaedb65955c7cbac30e7a35d9a0dfde154e9d2fc1ce6e875c64c0de92fc`。探针4025066983，VTref3.723V沿用原测试板例外；实际容量寄存器128KB，MCU标识寄存器及UID摘要已绑定，CPU仍运行。UOB=0x03FFFFFC、SLIB_CDR0/1均0，读保护/sLib未启用；额外只读备份16字节原始选项区，原件及摘要保留。未halt/reset、未写RAM/Flash或保护字节。

源仍为布局3、已安装应用 `b9aae95f31571e43ab79d8cdfe61f70588f8455fc492131dbfde97a793b35a44`，元数据代际12。实际Boot与候选共享ABI核对一致；新配置、早期FIFO、种子、单调计数及sLib材料分区在本次读回均为空白。对实际DPAPI材料在RAM解封、认证解密配置，核项目/设备凭据域HMAC与现有来源页一致、模型1.1.0一致；当前主队列2条保留，不改ID、原时间或归属。

新增离线 `protected_install_review.py`，先复用原包及更新规划器检查Boot/应用/布局/格式，再叠加工厂分区，拒绝备份不一致、目标状态不符、非空首次安装页、材料/应用摘要不符、越界修改、计数已消耗及错误sLib布局。仅允许应用、对应非活动元数据及指定工厂区域变化。目标整片SHA256为 `5c7a95ece5455035f6664d2c00b991c2acef00498df4e97f1e78e6aabf3fb2aa`，实际差异84个1KB页、86016字节；应用仍为已链接的81904字节候选 `514caeb689828af1e369ebbbce3588c732cba8b25bcc2fdf8b9e921fdd91c078`。Boot、0x08016000..0x08017000归档/溢出及0x0801F000..0x08020000来源/命令日志逐字节保留，计数空区与空指令保留页不生成无意义擦写。

目标整片含真实材料，只写 `target-review/target-flash.dpapi`；另生成随机非零、非全1的sLib口令，绑定本次源/目标摘要封存为 `protection-secret.dpapi`，不输出口令或其可枚举摘要。两份DPAPI封装均已解封回读核对；没有写明文目标BIN、秘密页或口令文件。人读审查为 `target-review/REVIEW.md`，机器页范围/摘要、源保护状态及执行门槛为 `install-review.json`；没有生成执行脚本或授权记录。

保护流程新增必须保留原选项配置的门槛：冻结厂商 `FLASH_ReadProtectConfig` 实现会先擦除全部选项字节，不能直接调用而遗失USR、DATA0/1、WRPRT0..3。仅计划低级访问保护，不启不可逆高级保护；实际实现及保护后读取行为尚未核定。厂商通用sLib OTP说明可支持D-Code只读材料路线，但其示例为其他型号，不能据此取消本板空指令页/受保护数据访问的实际验收；相关硬件门槛继续开放。解除sLib或读保护可能整片擦除，不承诺保护后普通J-Link无损回退。

端点只读预检：配置内CA有效至2026-11-21，但192.168.1.99的18883／18884均未监听。没有为完成审查自动启动或部署服务，回环授时测试通过不等于实板网络入口可达。写入前还须核定板端Broker/授时入口并验证实时健康，重新匹配实板源摘要和选项快照；若出现新增来源，须重新生成目标，不用旧源覆盖。栈峰值和计数寿命仍按原验收门槛保留。

新增7项审查边界测试通过，最终246项工具及实际C回归通过（39.982秒，`python-regression.log`）。本片完成SWD恢复、新鲜双备份、实际目标差异及加密封存审查，**未批准或执行安装，保护设置及实板自主恢复尚未通过**；不提交、不推送。

负责人随后明确“是否可以安装，直接安装”，已取得上述整片目标的安装、必要保护及受控启动授权，登记于 `protected-install-review-20261026-01/installation-authorization.json`；原审查的未授权状态仅表示生成当时状态，不再作为等待用户确认项。执行复核取得本型号官方RM Rev2.05原件及摘要：第76页列出的sLib启用顺序为先RANGE后PWD，而冻结旧SDK函数顺序为先PWD后RANGE，存在需要消解的执行依据差异。另第73页要求选项编程前使能内部HICK，并检查完成/错误标志，不能直接套用未验证的保护脚本。当前未形成通过验证的保护执行器，且板端18883/18884未监听；本轮在任何Flash/保护写入前停止，未halt/reset、未提交推送。授权已记录，后续应先解决执行器及服务入口，不能将半成品写入当作安装完成。


负责人随后要求“补齐这两项”，本轮沿用已记录的同一目标安装授权推进，未再次索取烧录批准。保护顺序以厂商F415专用SDK提交 `773f88703eddd7b49d72d36ae560b887f67ee9fb` 的 `flash_slib_enable` 为执行依据，采用先PWD后RANGE；该源码SHA256为 `84065280feafc68e54af17e1845541e0bddc50e819a5da3aa3b40f3e9fedc9d2`。与RM文字顺序的差异保留，不能说两份原文一致。新增 `at32_flash_protection.py` 和窄接口 `native_flash_protection.py`，绑定目标整片、UID和原选项快照，检查暂停/看门狗冻结/HICK/解锁/忙及错误标志，各等待上限3秒；没有解除sLib、解除FAP、高级保护或主Flash擦除恢复入口。

板端入口新增明确私网监听与单个来源限制，默认仍回环；MQTT桥仍转既有1883 Broker，不绕过设备认证、ACL或计量。签名授时使用原DPAPI私钥、冻结原生NTS探测器及双来源误差策略，HTTP200的160字节响应通过候选内工厂公钥、身份/挑战核验。TLS链/有效期/主机名及指定TLS1.2套件、真实Broker对无凭据CONNECT的拒绝通过。原CA/服务器证书缺SKI/AKI，Python3.13严格扩展检查首败保留；兼容验证保留CERT_REQUIRED、签名链和主机名，仅不声称通过STRICT扩展检查，未关闭TLS认证。入口检查原件在 `runtime-01/endpoint-proof.json`。

写前再次取得一致双备份，仍匹配已授权源 `661cffaedb65955c7cbac30e7a35d9a0dfde154e9d2fc1ce6e875c64c0de92fc`，334份构建输入摘要无漂移。按审查84页写入86016字节，保护前整片读回SHA256精确为 `5c7a95ece5455035f6664d2c00b991c2acef00498df4e97f1e78e6aabf3fb2aa`；Boot、归档/溢出、主来源和命令页保留。启用sLib后实读范围0x1D03A073、使能位8；CPU在RAM中只执行四条数据读取指令，成功取到材料公开头 `TLSV`/版本/长度，未导出秘密。临时J-Link传输文件继承当前用户专用ACL并逐次删除；安装阶段实际使用过临时明文传输文件，不能延用离线审查“从未写过明文文件”的描述。目标长期留存仍仅DPAPI封存。

首轮保护执行在追加FAP半字编程时被探针拒绝，原始错误保留于 `execute-01/execution.json`，执行工具原件先冻结于其 `executed-tool-snapshot/`，没有通过解锁或重擦掩盖失败。随后只读核对UOB=0x03FFFFFE、EPPS=0xFFFFFFFF、sLib使能/范围均正确，证明低级FAP已生效、USR/DATA/写保护的原有全FF设置保持不变，没有启高级保护；此时SWD选项读到的0是保护屏蔽，不能解释为选项实际全0。首轮回执中“失败后保持暂停”为本地控制流假设，后续DHCSR=0x01090001并未表示暂停，事实以两份诊断寄存器回执为准。根据当前专用SDK `flash_fap_enable(TRUE)` 的擦除即低级保护路线修正执行器：本板其余选项原本全FF，不追加冗余FAP编程；非默认选项在任何写入前拒绝，不能将本轮签成通用选项恢复工具。RM第74页明确调试态设置FAP后须POR，不能以软件系统复位替代，因此最终流程要求完整断电，禁止自动调试解锁。

负责人已确认拔下12V和J-Link USB、完整断电后只恢复12V；后续验收保持J-Link断开，没有PC RAM配置或时间注入。新板DHCP由192.168.1.61变为192.168.1.142，ARP观察为同一网口MAC 70-19-88-8E-A8-24；初始只允许旧地址的入口拒绝新地址，失败保留。核对后仅重启本轮持有的两项服务，明确允许实板新地址和本机192.168.1.99，没有扩大到整个子网。后续DHCP若再改址，需核对来源并调整台架入口；这不是公网或任意网络自主接入完成。

实板随后自主完成配置/种子供应、签名授时、TLS/MQTT，平台于2026-10-26T03:06:02Z转ONLINE。属性历史49点及影子取得新时间，三项真实查询 `readDoorState/readFirmwareVersion/readRelockDelay` 均SUCCEEDED，返回门关闭、网络版本2.2.0-dev/锁控14、回锁5秒；未下发开关锁或用户增删命令。负责人确认温度正常、无异味、网口灯正常。原两条来源的ID/原时间及物理页完整保留，但本轮新消息未匹配这两组旧messageId，不能宣称已补报或队列归零；后续独立核对它们的时间合法性、隔离、补报/回收。保护后不再连接J-Link冒充普通整片回读或无损回退。

最终264项Python/实际C工具回归通过（41.821秒，`protection-regression-final.log`），`git diff --check`通过。文档一致性20项通过；仓库文档验证命令同时运行的错误码注册表测试因现有重复码30071（设备图片INVALID与事件额度拒绝）失败，整体门禁不能写通过，本轮未改Java或借此扩项。两项阻塞及同候选安装/基础自主启动已取得本轮实物回执；计数寿命、栈峰值、长期稳定、RJ45复位反复恢复及旧来源补报回收仍未验收。汇总为 `protected-install-review-20261026-01/installation-closeout.json`，详细平台原件为 `runtime-01/platform-proof.json`；本轮不提交、不推送。


### R05-S1 旧来源隔离、补报与自动回收核对

本片按负责人指令只读核对旧来源及回收依据，没有连接J-Link、读写保护板、复位、下发MQTT/平台命令或修改数据库。审计原件在 `.private/at32-validation/legacy-sources-audit-20261026-01/`：`audit.json`、`receipt-readonly.sql`、`host-proof.json`、`live-platform.json` 和 `closeout.json`。输入为安装前一致双备份，且三个来源银行的字节逐一核对与已保护安装目标相同；它是受控安装时保留的记录快照，不能冒充保护后的实时页或启动早期FIFO快照。

| 核对项 | 实际证据与结论 |
| --- | --- |
| 原件清单 | 快照主队列2条（代际335）、隔离9/9条（代际11）、溢出0条（代际6），合计11个不同sourceRecordId、33个预分配messageId；模型主队列2条均1.1.0，隔离9条中6条1.1.0、3条1.0.0（modelSelector 0），不能以页头1.1.0概括单条原模型；银行CRC/身份域通过 |
| 时间合法性 | 11条原始秒值均落在2023-12-27～28，早于当前固件可信下界2024-01-01。主队列两条为 `01a1622e-ace7-7182-b5f1-9791a77227ab`（2023-12-27T10:57:41Z）及 `01a16261-296c-7e77-b82f-cab2cae4cf76`（2023-12-27T11:52:49Z）；不得用UUID生成时间、当前授时或导入时间覆盖原发生时间 |
| 平台是否已接收 | 先用正常公开API核当前设备读权限，再在同项目/设备范围内执行数据库READ ONLY事务及5秒查询上限，精确核33个ID：sys_inbox_message任意ID匹配0、完整设备/模型/类型的已提交业务身份匹配0、事件历史匹配0、消息日志匹配0。没有可用于删除这些来源的PERSISTED事实，不发送人工确认、不伪造业务回执 |
| 自动隔离为何未释放主槽 | 与实板候选绑定的C代码 `tl_lock_outbox_maintenance` 在隔离满载时保留主队列原件，继续处理其他发送/溢出；不会为腾槽覆盖旧隔离记录。用本次真实银行在ASan/UBSan宿主执行20轮维护，主2/隔离9/溢出0保持，所有页无写入、ID/原时间/原始字节无变化。因此不能宣称两条已搬走或当前队列已空 |
| 旧来源能否正常补报 | 当前 `tl_lock_outbox_source_batch` 对这11条均返回INVALID且消息数0；正常上行循环只处理主队列中可转换的来源，业务回执只关联已形成批次的原ID/模型/类型。隔离银行当前没有原始证据上报/补查/确认回收消费者，取得可信网络时间不会解除旧来源的时间不可信状态 |
| 有效新来源及普通回收 | 真实镜像宿主正例显式注入一条合成可信时间门磁边沿，仍可入队并编码，旧两条及隔离原件不变；该正例没有发布到真实平台。重新编译实际runtime回归，精确ID/模型/类型确认、部分确认跨复位、PUBACK不删源、全部业务事实后耐久删除、2050个隔离搬移中断点及3075个确认删除中断点通过。只签宿主代码资格，不能代替本候选当前实板Flash回收观测 |
| 运行状态 | 本轮正常API仍显示ONLINE，影子时间继续更新；保持J-Link断开。保护后的实时主/隔离/溢出及启动早期FIFO未读取，本轮不宣告物理槽位归零、旧来源成功补报或实板自动回收通过 |

核对已完成，旧来源“补报并自动回收”验收仍未通过；没有因为平台仍在线或宿主回归成功而划线。当前两条无效时间来源占用正常队列槽，隔离区满及无隔离证据接收/回收协议构成明确缺口。已有正常来源回执回收实现不因此回退为未开发，也不能把其历史通过套到隔离原件。

后继开发与测试继续归属R05-S1“隔离来源原始证据上报与确认回收”，不新增无关SDK/云端诊断项目：

| 工作内容 | 完成条件及测试边界 |
| --- | --- |
| 隔离证据合同与平台持久化 | 保留sourceRecordId、全部原messageId、原16字节/摘要、原模型/身份域、rawOccurredAt及不可信时间质量；平台receivedAt独立。幂等按设备域＋原来源ID校验内容一致，冲突拒绝；权限、租户/项目及敏感原件访问约束随正常设备身份校验，不将其转换成今天发生的业务事件或污染当前告警 |
| 专用业务确认与补查 | 只有原件及关联字段事务提交后才确认，确认精确绑定设备、来源ID、模型和摘要；未知/错误身份/模型/摘要/PUBACK不能删。补查及回执丢失用同一身份幂等，不伪造PROPERTY/EVENT的PERSISTED代替隔离证据接收 |
| 固件搬移与自动回收 | 接入隔离银行和因满载滞留的无效主来源；平台确认后才原子回收相应本地原件，释放空间后原有两阶段搬移继续；启动早期FIFO同样需核原件交接及背压，不能只清主队列。错误日期原值永久保存在平台证据中，不就地改日期后冒充正常补报 |
| 回归与真实验收 | 覆盖隔离9/9＋主2、断网/复位、回执丢失、重复交付、冲突及错误确认、目标已提交/本地未删与搬移/删除掉电；核原件一致、平台仅一份证据、当前告警无伪造新增、有效新报警不被旧记录堵塞，最终以设备可观测计数/记录ID证明本地自动释放 |
| 保护板安装边界 | 当前板已启用sLib/FAP，不能靠重新接J-Link读取普通整片或自动解锁推进。后继固件必须先形成具体候选、数据迁出/保留与恢复方案及对应保护板安装审查，不能为清队列擅自解除保护或整片擦除。现场动作放在该候选和验收准备完成后 |

本轮只新增受忽略的真实输入审计/宿主夹具并更新本页；文档policy-only和git diff --check通过，未重跑正文/错误码整体门禁。未改固件或平台业务源码，未清任何来源、未提交、未推送。

### R05-S1 隔离原件开发：后端更新合并与既有能力复用审查（2026-10-26）

按负责人要求先更新唯一主仓，基线从 `afdbbf0a` 快进至 `b3d2b988`。更新前130个文件已逐字节备份；四个上行/下行接入文件与远端重叠，其中 `RawUplinkKafkaConsumer` 存在文本冲突，现保留远端诊断观察注入和本地隔离原件分流两部分。其余三个自动合并文件已检查，远端命令准备/发布逻辑保留；非重叠文件因Git产生的换行变化恢复为原字节。备份及保留stash见本机忽略目录 `.private/at32-validation/git-update-20261026-01/`，未提交、未推送、未部署或写入实板。

| 既有模块能力 | 与新建Java文件的比较及处理 |
| --- | --- |
| telemetry：`DeviceMessageDiagnosticService`、`DiagnosticObservationRepository` | 诊断采集受开关、代次清除和查询窗口控制；观察事实明确不承担业务受理责任。不能用可清除的诊断记录作为固件删除唯一原件的依据，也不另建一套普通消息日志。隔离证据Controller/Service/Repository只提供不可修改证据存取及回收确认所需事实 |
| telemetry/ingestion：`UplinkReceiptQueryService`、既有业务回执 | 查询PROPERTY/EVENT的已提交inbox，不覆盖未校时原始条目、身份摘要或原件摘要。保留正常业务回执原实现；新增隔离Parser/Evidence和独立补查只覆盖这些缺失字段，不伪造普通事件已入库 |
| ingestion：`BrokerHandoffDispatcher.quarantine` | 仅保存损坏信封摘要及固定死信原因，不保存完整96字节来源和所有原ID，不能替代设备耐久原件归档。新Handler复用原接入身份、Topic解析及发布器，不新增Broker客户端或接入框架 |
| device/project/support：设备诊断准入、项目权限、RLS、预算 | 复用现有服务。日志与隔离证据读取的重复管理者/项目/设备检查已合并为同一私有方法；未另建认证、角色或租户隔离实现 |
| project：`DailyUsageContributor`及各域贡献器 | 新隔离贡献器只查询本域首次持久化事实，接入既有求和框架；不另建计费汇总或更新其他域计数器。运行日志贡献器只查询运行日志表，不能自动计入新增证据表 |
| project：新增`ProjectUplinkBillingService` | 现有公开准入绑定PROPERTY/EVENT原业务信封；隔离证据不能伪装此两类。保留远端计费逻辑，当前隔离候选仍需完成独立证据在不同收费路线下的合同兼容回归，不把“用量可汇总”写成“按量计费已验收” |

据此保留仅承载差异合同的隔离证据类，不重复开发已存在的消息观察、普通回执、权限、MQTT连接或收费引擎。新增合并回归断言：隔离来源在普通标准化和可选诊断观察之前完成独立分流；普通观察原有测试继续保留。此记录只覆盖源码合并与复用审查，隔离原件数据库故障回归、固件完整链接及保护板安装/真实回收仍未验收。

本轮定向回归实际执行50项：46项通过，`EmqxHttpCommandPublisherTests`中4项在构造JDK HttpClient时遇到Windows UnixDomainSockets `Invalid argument: connect`，尚未到达HTTP发布断言；保留失败日志，不记录为全绿。新增隔离分流与远端诊断观察兼容用例通过。日志位于上述目录 `backend-merged-tests-02.log`。

更新后Flyway启动检查发现新建隔离迁移旧号`V20261026_0100`与远端integration迁移重复；本机库只读核对未存在隔离两表、未执行该新脚本，因此按新编号安全重命名。现源码最高0170，唯一编号账0180、0190已分别由数据流publication和连接引用分配且尚未主集成，隔离迁移分配为`V20261026_0200__quarantined_source_evidence.sql`。本机`.git/info/exclude`的SQL总排除已为工程标准Flyway目录添加例外，该脚本已纳入Git暂存；移除了唯一对应的旧target资源副本，保留备份。原共享迁移及数据库历史未修改。0180、0190缺口仍使base-aware预约守卫拒绝候选，不能提前执行0200后再用乱序/repair掩盖缺口；待0180、0190真实就绪后再做完整顺序升级。当前数据库未执行0200，隔离候选仍属开发状态。

#### 两模块逐文件重复开发判断

以更新后的`b3d2b988`为比较基线，当前涉及17个Java文件（包含1个测试）和1个新增SQL。逐项判断如下，结论属于源码职责审查，不等于新功能已完成实板验收。

| 文件 | 处理结论及既有能力去向 |
| --- | --- |
| `DeviceQuarantineEvidence`、`DeviceQuarantineParser` | 保留差异实现：96字节条目、4个原ID、CRC/摘要、原模型/身份域、未校时uint32原时间及精确确认键；既有运行日志解析/普通回执没有这一合同 |
| `DeviceQuarantineRepository`、`JdbcDeviceQuarantineRepository` | 保留差异实现：完整不可变原件、同设备来源幂等、4个原ID跨来源唯一、首次接收时间不更新；既有日志批次只保摘要、诊断正文脱敏并定期清理，不能代替 |
| `DeviceQuarantineService`、`DeviceQuarantineController` | 保留证据事务、精确补查和只读查询；认证/权限/设备许可/RLS复用原服务，不新建权限体系。普通属性/事件的sys_inbox回执继续沿原逻辑 |
| `DeviceQuarantineUsageContributor` | 保留新事实表贡献查询，复用现有DailyUsageContributor汇总框架；只增加证据事实来源，不新增计费引擎。按量收费分支兼容仍待验证 |
| `DeviceDiagnosticService`、`DeviceDiagnosticRepository`、`JdbcDeviceDiagnosticRepository` | 在已有设备许可、预算和项目权限上增加原件入口。读取权限的重复代码已抽为`authorizeReadScope`，日志与证据共用；预算调用既有`device_runtime_log_reserve`，没有再建预算表 |
| `DeviceQuarantineUplinkHandler` | 保留独立协议分流和事务提交后的确认组织；既有`DeviceDiagnosticUplinkHandler`只处理log/time，`UplinkReceiptQueryHandler`只处理普通业务确认，Broker quarantine仅存损坏信封摘要 |
| `RawUplinkIngestionService`、`RawUplinkKafkaConsumer` | 扩展原分发链，分别覆盖实时受理及Kafka恢复入口，不启动第二套采集链。保留远端诊断观察；新增兼容回归证明隔离原件不会进入普通标准化/诊断采集 |
| `CommandDownlinkPublisher`、`EmqxHttpCommandPublisher` | 扩展原MQTT发布接口和实现，只增加隔离确认的载荷/Topic；复用原连接、凭据、路由及并发控制，未新增MQTT连接器 |
| `DeviceDiagnosticDeadLetterRecoverer` | 复用既有安全死信出口，将原件Topic纳入摘要处理，避免原始敏感条目被错误写入普通DLQ |
| `UplinkDiagnosticObservationEdgesTests` | 在原测试中新增分流兼容断言，无重复测试工程 |
| `V20261026_0200__quarantined_source_evidence.sql` | 两张表均为差异存储：`dev_quarantine_source`存原件及分离的原始时间/接收时间；`dev_quarantine_source_id`约束4个原ID的唯一归属。没有重复建立账号、设备、普通消息、告警、预算或用量汇总表。旧0100属于编号冲突，不能据此判断业务功能重复 |

最终结论：更新后未找到覆盖“完整原件持久化→精确原身份/摘要回执→固件可安全回收”的现成端到端实现；当前不整批删除新增类或SQL。已识别并合并公共权限检查的重复代码，其余保留差异能力且复用原基础设施。后继先补新增功能自身的数据库/权限/幂等/回执故障测试及收费路线兼容，再做固件完整链接、保护板安装审查与实板回收；当前未将其记为开发及验收全部完成。

### R05-S1 隔离原件开发：确认失败活性、后端合同与临时PG合同验证（2026-10-26）

本片承接上一节，只把“源码 + 宿主/单元 + 临时PG合同”推进到可复验状态；**实板安装、真实平台回执及9/9+主2回收仍未完成**，不改变上一节的验收边界。

| 验证项 | 实际结果 |
| --- | --- |
| 固件确认失败活性 | 原`quarantine_poll`对`TL_LOCK_INVALID/CONFLICT`每1秒无限重试同一pending，可能阻塞正常批次；现仅对`TL_JOURNAL_IO`保留pending重试，其余退出pending并按5秒退避重新扫描，期间不删除任何原件。见`jagonzn-device-sdk/at32/src/jagonzn_lock_runtime.c` |
| 新增固件宿主向量 | 覆盖主库无效原件在隔离9/9满载时直接上报并精确删除、溢出无效报警、旧1.0.0模型选择/错误模型不删、PC已确认竞态退出pending且后续正常批次不被阻塞；连同原确认丢失、1026个删除断电切点及IO失败重试全部通过。`runtime-vectors.log`与`runtime-single.log`均有5条隔离PASS |
| 完整宿主套件 | `host-full-03`回执`passed=true`、`runtimeVectorsPassed=true`，`hardwareExecuted/platformExecuted/flashExecuted`均为false；首次`host-full`在`client_host_cases.py`的lost-puback场景出现一次TLS=54，重跑通过，首败日志保留，不据此关闭客户端稳定性 |
| ARM链接与容量 | 当前源码（`lock_runtime.c` SHA256=`79e2b99c4f0111701c2803b2ee10a2da8ec428106a8948886d6956277268d0f9`）以布局3 Boot绑定构建通过：应用71600/81920字节、静态RAM32296/32768、linkExit=0、AXF/HEX/BIN一致，BIN SHA256=`041522925522924a04acc1cd1c786a4278f6047e59517e9474618fbd0da7cc49`；未烧录、未安装、未接实板，非自主启动构建 |
| 后端单元/合同 | `DeviceQuarantineTests`8/8（新增1.0.0已发布模型门）、`DeviceQuarantineUplinkHandlerTests`6/6（提交后才发回执、拒绝/空查询不发、外层事务拒绝、非隔离Topic忽略）、`UplinkDiagnosticObservationEdgesTests`17/17；均为宿主/单元层，不替代真MQTT |
| 临时PG合同 | 在一次性数据库中以最小`sys_project`/`dev_device`/RLS函数桩执行0200原文件：重复报告幂等且首次`received_at`不变、4个原ID持久化、跨来源复用allocated_id被唯一约束拒绝、RLS错误项目读0行/插入拒绝、UPDATE/DELETE被拒、原始秒0与4294967295可存、-1与4294967296及95字节被CHECK拒绝；库已DROP。**不是主库迁移，不完成0180/0190顺序升级资格** |

**原件模型记录更正：** 9条隔离原件为6条1.1.0与3条1.0.0（`modelSelector=0`），不是“均1.1.0”。后端`publishedModel`必须证明该设备类型的1.0.0仍为已发布版本；否则这3条会被永久拒绝，隔离区无法腾空。应用层已覆盖“1.0.0发布才接收、未发布拒绝”的门，但真实设备类型的发布事实尚未在目标库核对，必须列为实板验收前置。

**仍未完成：** 0200主库迁移与0180/0190顺序升级；保护板安装审查/受控安装；真实平台属性/事件隔离分流、专用回执、回执丢失、9/9+主2实际回收及“有效新报警不被旧记录堵塞”的可观测计数；按量收费路线兼容；README/索引与提交范围。新增测试`DeviceQuarantineTests.java`、`DeviceQuarantineUplinkHandlerTests.java`尚未纳入Git暂存，当前工作树不是可提交候选。文档门禁本次被既有固定原件`jagonzn-service/src/test/resources/console-task-solar/newyork-20260308.json`的SHA256与冻结清单不匹配阻断（非本片改动，不能通过改摘要掩盖）；本片仅完成`git diff --check`及手工链接核对，未认领整体文档门禁通过。

证据在`.private/at32-validation/quarantine-dev-02/`：`host-full-03/host-receipt.json`、`host-full-03/runtime-vectors.log`、`host-full-03/runtime-single.log`、`app-arm-03/build-receipt.json`、`q_test.sql`、`q_test.log`、`device-tests-02.log`、`handler-tests-01.log`；首次失败在`host-full/client_host_cases.py.log`，17项接入回归在`.private/at32-validation/quarantine-audit-20261026-02/ingestion-test-06.log`。

**2026-11-12 平台测试身份与JG-M01模型/设备。** 按负责人提供的专用测试账号，在租户`f2b7de77-55a8-46b5-ab55-30356418135c`、项目`66cdf1e1-4346-4aa8-8260-b677acde9055`（Key `console-design-20261022-66cdf1e1`，OWNER）创建测试类型`jg_m01_platform_20261112`（`01a1cf37-4bcf-77fe-bd9a-b2201fce1b47`）与设备`jg_m01_platform_20261112`（`01a1cf37-c24e-7823-a10b-e5d6a47a797e`）。物模型采用`jg_m01_tamper_notice.json`的7属性/5事件及`jg_m01_full_commands.json`的15命令，发布为v1 PUBLISHED，最新物模型版本1.0.0（摘要`f1da60a66bc1620e2e56ed2dbd57259c03e145ba212c00fe5c6659995a123e37`）；一机一密凭据`01a1cf37-c5db-74fd-a2f8-4ad1d250bb9d`（ACCESS_TOKEN）仅在创建响应返回，已DPAPI封存于`.private/at32-validation/continuation-20261112/platform/device-credential.dpapi`；项目作用域会话（accessToken/expiresAt/refresh cookie）另封存为`platform/sdk-session.dpapi`，供后续SDK平台入口使用，均未写入正文或Git。首次仅用租户令牌创建触发RLS 500，改用`/auth/switch-project`取得带pid的令牌后成功；中途限流429按既有定义幂等续建，未产生重复属性/事件/命令。该记录只证明平台对象与凭据存在，未连接设备、未下发命令、未证明MQTT在线或任何实物动作。

**真实隔离联调前置（2026-11-12实测）。** 本机API 8080与PostgreSQL 5432可达；1883未取得本机监听证据，18883/18884未监听，测试板`192.168.1.142` ICMP不可达。真实隔离原件上报/补查/回收至少还需要：已归属且可核健康的Broker/后端/TLS桥/双NTS授时入口、隔离测试库与设备身份、设备在线及当轮上报授权；当前不启动未确认归属的服务、不下发命令、不把平台对象或凭据创建当作联调通过。

**2026-11-12 隔离合同回归复核（HEAD `5648dc2f`）。** 本轮重跑宿主/单元合同，不连接设备：`DeviceQuarantineTests` 8/8、`DeviceQuarantineUplinkHandlerTests` 6/6、`UplinkDiagnosticObservationEdgesTests` 17/17通过；固件侧隔离/确认/回收向量包含在`host-uart-diag-09`完整宿主套件中通过。`DeviceQuarantineReadHttpTests` 首次6项中5项通过，`completeProductionMigrationAndAppOwnershipAreVerified`因测试硬编码期望549/545条迁移而当前库为881/877失败；核对当前主源码迁移为877条、另有4个测试探针后，更新测试期望为881/877并重跑 **6/6通过**。这是测试计数口径修正，不是迁移内容或隔离业务逻辑变更；仍不把宿主/临时Testcontainers通过扩大为真实设备上报或实板回收。首次失败与修正后回执均在`.private/at32-validation/continuation-20261112/`，汇总分别见`backend-tests-01.json`（首次5/6）与`backend-tests-02.json`（修正后6/6）及本轮Maven报告。
