---
aliases:
  - AT32 智能锁 MQTT SDK 详细参考附录
tags:
  - device-sdk
  - smart-lock
  - mqtt
  - handoff
  - appendix
audience: embedded-and-qa-engineers
status: active
last_updated: 2026-12-01
---

# 安智云（jagonzn-service）AT32 智能锁 SDK 详细参考附录（77 文件清单、全量报文样例与内联 JSON 模板）

> **定位说明**：本文是 [AT32 智能锁嵌入式 MQTT SDK 开发与接入指南](AT32_EMBEDDED_MQTT_SDK_GUIDE.md) 与 [AT32 智能锁平台侧建模与测试联调指南](AT32_PLATFORM_MODEL_AND_QA_GUIDE.md) 的**详细展开补充手册**，专门补齐以下三项内容：
> 1. **附录 A**：`jagonzn-device-sdk/at32/src/` 全部 **77 个 `.h/.c` 文件** 逐文件职责、依赖与复用总表；
> 2. **附录 B**：全部 **5 个独立事件** 与 **15 个下行命令（C01～C15）** 的完整 MQTT 收发 JSON 报文样例；
> 3. **附录 C**：**单文件独立外发自包含模板**——内联完整物模型 JSON、告警规则模板、依赖锁文件与 Flash 分区配置（脱离 Git 仓库单独外发文档时无需点击外部相对链接）。

---

## 附录 A：AT32 SDK 全部 77 个源码文件逐文件职责总表

代码根目录：`jagonzn-device-sdk/at32/src/`（纯 C99，无 `malloc`，零硬编码 IP/路径）。下表“基线行数”指纯逻辑基线行数（补全中文注释后文件行数会相应增加，编译后目标码 ROM/RAM 体积零变化）。

### A.1 L1 层：平台协议与安全接入核心（17 文件 — 强烈推荐跨芯片/跨模组直接复用）

| # | 文件名 | 基线行数 | 外部依赖 | 核心职责与关键接口 | 移植/复用建议 |
| --- | --- | --- | --- | --- | --- |
| 1 | `jagonzn_bearssl_profile.h` | 10 | `bearssl.h` | 声明最小 BearSSL TLS 1.2 配置函数 `tl_bearssl_profile` | 复用或替换为目标平台 TLS 栈 |
| 2 | `jagonzn_bearssl_profile.c` | 25 | 无（经 `.h` 引 BearSSL） | 锁定 `TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256`、P-256 与 X.509 严格校验 | 直接复用 |
| 3 | `jagonzn_client.h` | 86 | 无 | 定义 `tl_test_config`、`tl_transport`、`tl_status` 及客户端状态机与所有回调接口 | **核心入口，直接复用** |
| 4 | `jagonzn_client.c` | 477 | BearSSL（经 profile） | TLS+MQTT 主轮询引擎（CONNECT/SUB/PING/QoS1 单在途重发/UUIDv7/HMAC 域摘要/命令与回执分流） | **直接复用** |
| 5 | `jagonzn_command.h` | 51 | 无 | 定义 `tl_command_cache`、`tl_command_input`、`tl_command_reply` 及命令分发/回执解析 API | **直接复用** |
| 6 | `jagonzn_command.c` | 367 | 无 | 有界封闭 JSON 子集解析器、命令 8 槽去重、三态回复编码、`down/uplink/receipt` 与 `down/quarantine/receipt` 解析 | **直接复用** |
| 7 | `jagonzn_cycle_clock.h` | 16 | 无 | 基于 32 位硬件周期计数器（如 DWT CYCCNT）的防溢出毫秒推进内联工具 | 通用 Cortex-M 直接复用 |
| 8 | `jagonzn_format.h` | 19 | 无 | UUIDv7 解析/格式化/去重检查及无浮点轻量 `tl_snprintf/tl_vsnprintf` 声明 | **直接复用** |
| 9 | `jagonzn_format.c` | 102 | 无 | 实现 UUIDv7 严格校验/编码、16B 集合查重与低 ROM 占用格式化（避免引入浮点 stdio） | **直接复用** |
| 10 | `jagonzn_mqtt.h` | 36 | 无 | 定义上行路由枚举（属性/5 事件/回执补查/隔离/日志）与 MQTT 组包/拆帧 API | **直接复用** |
| 11 | `jagonzn_mqtt.c` | 286 | 无 | MQTT 3.1.1 CONNECT（`project/device` + 64B hex token）、SUBSCRIBE、PUBLISH（QoS1/非 retained/DUP）、拆帧 | **直接复用** |
| 12 | `jagonzn_network_ip.h` | 24 | `jagonzn_board_port.h` | DHCP 轮询限频（1s 周期、抗回绕）与 IPv4 读取封装 | CH395 专用，新模组替换 |
| 13 | `jagonzn_network_port.h` | 11 | 无 | TCP 动态源端口轮换器（`0xC000..0xFFFF`），避免重连撞上服务端 `TIME_WAIT` | **直接复用** |
| 14 | `jagonzn_quarantine.h` | 9 | 无 | 定义未校时隔离原件待发上下文 `tl_quarantine_pending` 及准备/补查/回执匹配 API | 可选复用（双板未校时场景） |
| 15 | `jagonzn_quarantine.c` | 26 | `bearssl.h` | 将 96B Flash 原件序列化为 Hex 与 SHA-256，编码 `up/quarantine/report` / `query` | 可选复用 |
| 16 | `jagonzn_signed_time.h` | 19 | 无 | 定义 80B 签名授时挑战与 160B ECDSA P-256 授时响应验证结构 | 如改用 ADR0367 或 RTC 可选 |
| 17 | `jagonzn_signed_time.c` | 30 | `bearssl.h` | 构造随机 nonce 授时挑战并验证服务器 P-256 签名、时间区间与不确定度 | 同上 |

### A.2 L2 层：JG-M01 智能锁业务、持久化与升级引擎（20 文件）

| # | 文件名 | 基线行数 | 外部依赖 | 核心职责与关键接口 | 移植/复用建议 |
| --- | --- | --- | --- | --- | --- |
| 18 | `jagonzn_door.h` | 14 | 无 | 定义门磁消抖状态机 `tl_door_source`（显式配置关门电平极性） | **直接复用** |
| 19 | `jagonzn_door.c` | 33 | 无 | 实现约 1s 连续电平消抖与采样超时失效保护（防止卡死输出过时门态） | **直接复用** |
| 20 | `jagonzn_lock_control.h` | 88 | 无 | 定义 13 种 UART 操作枚举、命令计划 `tl_lock_plan`、执行槽与 `taint` 隔离标志 | JG-M01 直接复用；新锁参考 |
| 21 | `jagonzn_lock_control.c` | 249 | 无 | 13 种锁控命令参数校验与 UART 载荷编码、15s 新鲜度校验、A2/09/心跳/门磁完成状态机与 `taint` 隔离 | 同上 |
| 22 | `jagonzn_lock_journal.h` | 40 | 无 | 定义 Flash 双页命令去重日志 `tl_lock_journal`（15 槽、HMAC 参数指纹）及存储回调 | **高价值掉电去重，推荐复用** |
| 23 | `jagonzn_lock_journal.c` | 190 | 无 | 双页 1KB 原子追加/提交标记、CRC 校验、防回拨过期回收（>20s）与人工 OPEN 对账 | **推荐复用** |
| 24 | `jagonzn_lock_outbox.h` | 57 | 无 | 定义三银行（主/归档/溢出，各 9 槽）可靠上行队列 `tl_lock_outbox` 与身份域绑定 API | **高价值离线队列，推荐复用** |
| 25 | `jagonzn_lock_outbox.c` | 462 | 无 | 双页代际切换、96B 条目持久化、按原模型重建 JSON 批次、业务回执核销、跨区搬移与隔离扫描 | **推荐复用** |
| 26 | `jagonzn_lock_runtime.h` | 66 | 无 | 定义锁具总运行时 `tl_lock_runtime`、特性标志 `tl_runtime_features` 与主循环入口 | JG-M01 直接复用 |
| 27 | `jagonzn_lock_runtime.c` | 626 | 无 | 15 条命令总分派、UART 帧处理、离线补报/回执补查/隔离回收调度、`up/log` 诊断日志编码 | JG-M01 直接复用；新锁改写命令表 |
| 28 | `jagonzn_lock_seal.h` | 10 | 无 | 声明加密用户登记解封接口 `tl_lock_seal_open` | **直接复用（安全登记必选）** |
| 29 | `jagonzn_lock_seal.c` | 45 | `bearssl.h` | 实现 HMAC-SHA256 密钥派生 + AES-256-GCM 50B 密文解密/AAD 鉴权与 `volatile` 密钥擦除 | **直接复用** |
| 30 | `jagonzn_lock_uart.h` | 51 | 无 | 定义锁控心跳 `tl_uart_heartbeat`、帧缓冲、16 字分类诊断 `tl_board_uart[16]` 与编解码 API | JG-M01 串口协议专用 |
| 31 | `jagonzn_lock_uart.c` | 231 | 无 | `55 AA` 帧拆包/累加校验/50ms 超时截断、22B 心跳解析、16B 周期网口心跳与 CRC8 记录生成 | JG-M01 串口协议专用 |
| 32 | `jagonzn_lock_uplink.h` | 60 | 无 | 定义上行转换上下文 `tl_lock_uplink`、消息批次 `tl_lock_batch` 与传感器/记录转换 API | **直接复用** |
| 33 | `jagonzn_lock_uplink.c` | 248 | 无 | 将门磁变化与 16B 原始记录转换为标准属性 JSON 与 5 类独立事件 JSON（含 CRC8 复验与日期格式化） | **直接复用** |
| 34 | `jagonzn_storage_layout.h` | 20 | 无 | 定义 4 页 / 8 页业务 Flash 页编号到 AT32 绝对物理地址的映射（Layout 2/3/4） | 新 MCU 需按实际 Flash 地图修改 |
| 35 | `jagonzn_stack_watermark.h` | 28 | 无 | 栈区魔数涂抹与已写入最深范围下界扫描（纯诊断辅助） | Cortex-M 通用可选 |
| 36 | `jagonzn_upgrade.h` | 51 | 无 | 定义 Bootloader v2/Layout3/4 升级清单 `tl_upgrade_manifest` 与状态机（STAGED/ARMED/INSTALLING/INSTALLED） | 仅原板 128KB 压缩升级方案 |
| 37 | `jagonzn_upgrade.c` | 180 | `puff_stream.h`, `bearssl.h` | 实现双页元数据仲裁、SHA-256 完整性与 Boot ABI 校验、8KB 窗口流式 raw-DEFLATE 解压写入 | 仅原板方案；大 Flash 新板建议直接 A/B 双槽 |

### A.3 L3A 层：AT32F415 板级适配、主循环与自主启动（18 文件 — 仅原板复用，新硬件重写 BSP）

| # | 文件名 | 基线行数 | 外部依赖 | 核心职责与关键接口 | 移植/复用建议 |
| --- | --- | --- | --- | --- | --- |
| 38 | `jagonzn_board_boot.h` | 18 | 无 | 定义自主启动输入结构 `tl_board_boot_inputs`（绑定启动会话、早期队列、受保护配置与熵源） | 仅 AT32 自主启动路线 |
| 39 | `jagonzn_board_main.c` | 455 | 无（经 `board_port.h`） | 应用程序主入口 `main()`、`SysTick_Handler`、`HardFault_Handler`、CH395 收发调度、UART/门磁/运行时总接线 | **原板直接复用；新板作参考主循环重写** |
| 40 | `jagonzn_board_port.h` | 23 | `at32f4xx.h`, `CH395INC.H`, `CH395CMD.H` | 板级 HAL 声明（外设初始化、看门狗、PB3 门磁、USART1 锁控读写、CH395 复位、尾部 Flash 读写擦） | **新板重写 HAL 接口** |
| 41 | `jagonzn_board_port.c` | 168 | `CH395CMD.C` | AT32F415 外设驱动：DWT/SysTick、USART1(PB6/7 19200bps)、USART2(PA2/3 57600bps)、PB3、IWDG 8s、片内 Flash | **新板重写** |
| 42 | `jagonzn_board_protected_boot.c` | 49 | `bearssl.h` | 装配片内真实受保护启动材料（读取 sLib 凭据、解密长效配置、校验种子、打开早期队列并共享启动工作区） | 仅 AT32F415 sLib 保护板 |
| 43 | `jagonzn_boot_client.h` | 12 | 无 | 声明 `tl_boot_client_prepare`：将解密配置、凭据、可信 UTC 与随机种子装填为 `tl_test_config` | 自主启动层复用 |
| 44 | `jagonzn_boot_client.c` | 17 | 无 | 实现上述装填逻辑并补计验签/解析耗时（保证时间锚点不丢精度） | 同上 |
| 45 | `jagonzn_boot_config.h` | 17 | 无 | 定义受保护配置读取源 `tl_boot_config_source` 及密钥供应回调 | 同上 |
| 46 | `jagonzn_boot_config.c` | 22 | 无 | 从双页配置区读取加密信封并校验身份域后解密出 `tl_long_config` | 同上 |
| 47 | `jagonzn_boot_main.c` | 85 | `at32f4xx.h`, `bearssl.h` | 8KB Bootloader 入口：初始化看门狗、验签/恢复应用镜像、清理中断并汇编切换 MSP 跳转到应用 | 仅 AT32F415 原板 Bootloader |
| 48 | `jagonzn_bootstrap.h` | 25 | 无 | 定义无阻塞自主启动状态机 `tl_bootstrap` 与端口表 `tl_boot_ports` | 自主启动路线复用 |
| 49 | `jagonzn_bootstrap.c` | 35 | 无 | 推进“加载配置 → 等联网 → 签名授时 → 提取凭据交接 TLS”四阶段状态机（期间持续采集串口） | 同上 |
| 50 | `jagonzn_startup_session.h` | 24 | 无 | 定义自主启动完整会话上下文 `tl_startup_session`（整合 bootstrap、熵推进与 CH395 授时） | 同上 |
| 51 | `jagonzn_startup_session.c` | 33 | 无 | 协调启动阶段各回调，完成后一次性交接 `tl_test_config` 并擦除临时敏感材料 | 同上 |
| 52 | `jagonzn_time_ch395.h` | 15 | 无 | 定义基于 CH395 Socket 1（与 Socket 0 互斥）的 HTTP 签名授时传输状态机 | CH395 专用 |
| 53 | `jagonzn_time_ch395.c` | 49 | `time_ch395_mock.h`（仅测试宏） | 实现 CH395 Socket 1 建链、发送 80B 挑战请求、接收 160B 签名响应及超时清理 | CH395 专用 |
| 54 | `jagonzn_time_http.h` | 8 | 无 | 声明极简 HTTP 签名授时请求/响应编解码接口（零动态分配） | 如沿用签名授时服务可复用 |
| 55 | `jagonzn_time_http.c` | 35 | 无 | 拼装固定 POST HTTP 报文并严格解析 Content-Length=160 响应体 | 同上 |

### A.4 L3B 层：受保护配置存储、早期队列、熵演进与 sLib 材料（22 文件 — 仅 AT32F415 片内保护路线）

| # | 文件名 | 基线行数 | 外部依赖 | 核心职责与关键接口 | 移植/复用建议 |
| --- | --- | --- | --- | --- | --- |
| 56 | `jagonzn_config_envelope.h` | 11 | 无 | 声明 836B 配置认证加密信封的封装/解封接口（AES-256-GCM） | 如新板需片内加密配置可复用 |
| 57 | `jagonzn_config_envelope.c` | 27 | `bearssl.h` | 以独立供应密钥 + 12B Nonce + 身份域 AAD 加密/解密长效配置 | 同上 |
| 58 | `jagonzn_config_flash.h` | 17 | 无 | 声明配置页、早期来源页与种子页的 AT32 片内 Flash 分区适配器 | AT32F415 分区专用 |
| 59 | `jagonzn_config_flash.c` | 63 | 无 | 按固定白名单物理页地址封装读/擦/半字写（拒绝任意地址越界写） | AT32F415 专用 |
| 60 | `jagonzn_config_security.h` | 15 | 无 | 定义受保护凭据记录 `tl_credential_record` 与 P-256 公钥点校验声明 | 自主启动安全层复用 |
| 61 | `jagonzn_config_security.c` | 32 | `bearssl.h` | 在 P-256 曲线上验证 65B 未压缩公钥点合法性（防无效曲线/无穷远点） | 复用 |
| 62 | `jagonzn_config_store.h` | 21 | 无 | 定义通用双页安全配置存储端口 `tl_config_storage` 与读写接口 | 复用 |
| 63 | `jagonzn_config_store.c` | 65 | 无 | 双页 1KB 掉电安全读写、代际仲裁与 CRC32 校验 | 复用 |
| 64 | `jagonzn_early_import.h` | 10 | 无 | 声明早期来源身份域计算与导入主队列接口 | 双板自主启动可选 |
| 65 | `jagonzn_early_import.c` | 29 | `bearssl.h` | 将启动前捕获的锁控原始记录按冻结导入时间安全迁入持久隔离队列 | 同上 |
| 66 | `jagonzn_early_store.h` | 28 | 无 | 定义启动前未联网窗口的早期来源双页缓冲 `tl_early_store`（最多 29 条） | 同上 |
| 67 | `jagonzn_early_store.c` | 86 | 无 | 捕获建链前的锁控事件心跳并落盘，绑定导入时间戳且保持原始发生时间不被伪造 | 同上 |
| 68 | `jagonzn_entropy_state.h` | 14 | 无 | 定义持久化熵状态存储接口与每次启动前向安全演进 API | 无硬件 TRNG 芯片可复用 |
| 69 | `jagonzn_entropy_state.c` | 20 | `bearssl.h` | 基于 HMAC-SHA256 演进 32B 种子并派生本次启动熵，写回新种子后擦旧态 | 无 TRNG 芯片可复用 |
| 70 | `jagonzn_long_config.h` | 17 | 无 | 定义无明文 `token` 的长效网络/CA/授时公钥配置结构 `tl_long_config` | 自主启动复用 |
| 71 | `jagonzn_long_config.c` | 64 | 无 | 实现 `tl_long_config` 定长二进制序列化/反序列化与全字段格式/P-256 严格校验 | 同上 |
| 72 | `jagonzn_seed_counter.h` | 9 | 无 | 声明 2048 槽一次性半字单调烧录计数器（约 1024 次启动防重放） | AT32F415 片内防回滚专用 |
| 73 | `jagonzn_seed_counter.c` | 31 | 无 | 仅允许顺序将空 `0xFFFF` 半字烧写为非空，运行时禁止擦除或回退 | 同上 |
| 74 | `jagonzn_seed_store.h` | 16 | 无 | 定义带单调计数保护的种子演进存储器 `tl_seed_store` | 同上 |
| 75 | `jagonzn_seed_store.c` | 54 | `bearssl.h` | 将单调计数与种子页强绑定，防止快照回滚复用同一随机种子/Nonce | 同上 |
| 76 | `jagonzn_slib_material.h` | 20 | 无 | 定义 AT32F415 sLib 只读保护区材料结构 `tl_slib_material` 与加载 API | AT32F415 硬件 sLib 专用 |
| 77 | `jagonzn_slib_material.c` | 76 | 无 | 启动时核验芯片低级 FAP 与 sLib 保护寄存器生效后才允许读取设备根凭据与配置密钥 | AT32F415 硬件 sLib 专用 |

---

## 附录 B：全量 5 个独立事件 + 15 个下行命令完整 JSON 报文样例

> 约定：下列所有样例中，Topic 前缀简写为 `{P} = tc/v1/{projectKey}/{deviceKey}`；全部使用 **QoS 1、`retained = false`**；实际发包时 `messageId` / `sourceRecordId` / `commandId` / `requestId` 均须替换为实时生成的标准小写 UUIDv7，`occurredAt` 为合法 RFC3339 UTC。

### B.1 全部 5 个独立事件上行报文样例

#### E01：`doorChanged`（门磁变化，INFO）
- **Topic**：`{P}/up/event/doorChanged`
```json
{
  "messageId": "019a1b2c-1001-7000-8000-000000000001",
  "modelVersion": "1.1.0",
  "occurredAt": "2026-12-01T10:00:05Z",
  "params": {
    "sourceRecordId": "019a1b2c-1000-7000-8000-000000000001",
    "doorOpen": true
  }
}
```
*(注：若由锁控记录伴随触发，可附带可选字段 `rawRecordType`、`unlockCount`、`bleConnected`；纯 PB3 门磁触发时仅发送上述 2 个必填参数。)*

#### E02：`unlockRecord`（开锁记录，INFO — 密码开锁 / 远程开锁 / MF 卡开锁）
- **Topic**：`{P}/up/event/unlockRecord`
- **本地/动态密码开锁（带 `passwordIndex`，省略 `cardUid`）**：
```json
{
  "messageId": "019a1b2c-1002-7000-8000-000000000002",
  "modelVersion": "1.1.0",
  "occurredAt": "2026-12-01T10:01:12Z",
  "params": {
    "sourceRecordId": "019a1b2c-1002-7000-8000-000000000000",
    "doorOpen": true,
    "rawRecordType": 14,
    "unlockCount": 21,
    "bleConnected": false,
    "method": "LOCAL_PASSWORD",
    "passwordIndex": 3
  }
}
```
- **MF 实体卡开锁（带 8 位大写十六进制 `cardUid`，省略 `passwordIndex`）**：
```json
{
  "messageId": "019a1b2c-1003-7000-8000-000000000003",
  "modelVersion": "1.1.0",
  "occurredAt": "2026-12-01T10:02:18Z",
  "params": {
    "sourceRecordId": "019a1b2c-1003-7000-8000-000000000000",
    "doorOpen": true,
    "rawRecordType": 12,
    "unlockCount": 22,
    "bleConnected": false,
    "method": "MF_CARD",
    "cardUid": "A1B2C3D4"
  }
}
```
- **远程开锁（`method = "REMOTE"`, `rawRecordType = 11`，不带 `passwordIndex` 和 `cardUid`）** / **动态密码开锁（`method = "DYNAMIC_PASSWORD"`, `rawRecordType = 10`，可选带 `passwordIndex`）** 同理。

#### E03：`abnormalOpen`（异常开门，WARNING）
- **同步发属性 `{P}/up/property/report`**：`payload` 含 `"abnormalOpenNotice": 1`
- **事件 Topic**：`{P}/up/event/abnormalOpen`
```json
{
  "messageId": "019a1b2c-1004-7000-8000-000000000004",
  "modelVersion": "1.1.0",
  "occurredAt": "2026-12-01T10:05:00Z",
  "params": {
    "sourceRecordId": "019a1b2c-1004-7000-8000-000000000000",
    "doorOpen": true,
    "rawRecordType": 15,
    "unlockCount": 22,
    "bleConnected": false
  }
}
```

#### E04：`passwordTrialLimit`（密码试错 5 次，WARNING）
- **同步发属性 `{P}/up/property/report`**：`payload` 含 `"passwordTrialNotice": 1`
- **事件 Topic**：`{P}/up/event/passwordTrialLimit`
```json
{
  "messageId": "019a1b2c-1005-7000-8000-000000000005",
  "modelVersion": "1.1.0",
  "occurredAt": "2026-12-01T10:06:30Z",
  "params": {
    "sourceRecordId": "019a1b2c-1005-7000-8000-000000000000",
    "doorOpen": false,
    "rawRecordType": 13,
    "unlockCount": 22,
    "bleConnected": false
  }
}
```

#### E05：`tamperNotice`（防拆发生通知，WARNING）
- **同步发属性 `{P}/up/property/report`**：`payload` 为 `{"tamperNotice": 1}`
- **事件 Topic**：`{P}/up/event/tamperNotice`
```json
{
  "messageId": "019a1b2c-1006-7000-8000-000000000006",
  "modelVersion": "1.1.0",
  "occurredAt": "2026-12-01T10:08:45Z",
  "params": {
    "sourceRecordId": "019a1b2c-1006-7000-8000-000000000000",
    "rawPath": 8,
    "rawState": 1,
    "unlockCount": 22
  }
}
```

---

### B.2 全部 15 个下行命令（C01～C15）完整收发 JSON 样例

所有命令下行 Topic 均为 `{P}/down/command/{commandId}`，上行回复 Topic 均为 `{P}/up/command/{commandId}/reply`。异步耗时指令在发串口前**先回一条 `ACK`**（`{"messageId":"...","occurredAt":"...","status":"ACK","output":{}}`），再依据真实硬件结果回 `SUCCESS` 或 `FAILED`。

#### C01：`readDoorState`（读取门磁状态 — 同步只读）
```json
// 下行 down/command/{commandId}
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"readDoorState","input":{},"attempt":1}

// 上行回复（成功）
{"messageId":"019a1b2c-2001-7000-8000-000000000001","occurredAt":"2026-12-01T10:10:00Z","status":"SUCCESS","output":{"doorOpen":false}}

// 上行回复（门磁尚未稳定或采样失效）
{"messageId":"019a1b2c-2001-7000-8000-000000000002","occurredAt":"2026-12-01T10:10:00Z","status":"FAILED","errorCode":"STATE_UNAVAILABLE","output":{}}
```

#### C02：`openLock`（远程开锁 — 异步确认）
```json
// 下行
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"openLock","input":{},"attempt":1}

// 上行先回 ACK
{"messageId":"019a1b2c-2002-7000-8000-000000000001","occurredAt":"2026-12-01T10:11:00Z","status":"ACK","output":{}}

// 上行终态（门磁跃迁或 Path1 关联成功）
{"messageId":"019a1b2c-2002-7000-8000-000000000002","occurredAt":"2026-12-01T10:11:04Z","status":"SUCCESS","output":{"unlockCount":23}}

// 上行终态（上次 OPEN 未决屏障 / 门已开基线不符 / 确认超时）
{"messageId":"019a1b2c-2002-7000-8000-000000000003","occurredAt":"2026-12-01T10:11:09Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```

#### C03：`closeLock`（关锁 — 异步确认）
```json
// 下行
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"closeLock","input":{},"attempt":1}

// 上行终态（门磁确认模式下门开→门关成功）
{"messageId":"019a1b2c-2003-7000-8000-000000000002","occurredAt":"2026-12-01T10:12:02Z","status":"SUCCESS","output":{}}
```

#### C04：`readRelockDelay`（读取回锁时间）
```json
// 下行
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"readRelockDelay","input":{},"attempt":1}

// 上行终态（收到 UART 0x09 回包后）
{"messageId":"019a1b2c-2004-7000-8000-000000000002","occurredAt":"2026-12-01T10:13:01Z","status":"SUCCESS","output":{"seconds":5}}
```

#### C05：`setRelockDelay`（设置回锁时间 — 写后自动读回核验）
```json
// 下行
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"setRelockDelay","input":{"seconds":6},"attempt":1}

// 上行终态（正 A2 + 补查 UART 0x09 读回等于 6 后）
{"messageId":"019a1b2c-2005-7000-8000-000000000002","occurredAt":"2026-12-01T10:14:01Z","status":"SUCCESS","output":{}}
```

#### C06：`cancelLockAlarm`（取消锁控板报警）
```json
// 下行
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"cancelLockAlarm","input":{},"attempt":1}

// 上行终态（当前锁控板缺专用解除证明，保守回报未知；不自动清平台告警）
{"messageId":"019a1b2c-2006-7000-8000-000000000002","occurredAt":"2026-12-01T10:15:01Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```

#### C07：`setBuzzer`（设置蜂鸣器）
```json
// 下行（operation: 0..255）
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"setBuzzer","input":{"operation":1},"attempt":1}

// 上行终态（缺专用完成回执时）
{"messageId":"019a1b2c-2007-7000-8000-000000000002","occurredAt":"2026-12-01T10:16:01Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```

#### C08：`playVoice`（播放语音）
```json
// 下行（voiceId: 0..255，如 11=0x0B 按键声）
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"playVoice","input":{"voiceId":11},"attempt":1}

// 上行终态（缺专用完成回执时）
{"messageId":"019a1b2c-2008-7000-8000-000000000002","occurredAt":"2026-12-01T10:17:01Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```

#### C09：`registerPasswordUser`（登记密码用户 — 强制 AES-GCM 密文）
```json
// 下行（requestId 为独立 UUIDv7，sealed 为 100 位 HEX = 12B nonce + 22B ciphertext + 16B tag）
{
  "targetDeviceKey": "jg_m01_lock_01",
  "commandKey": "registerPasswordUser",
  "input": {
    "requestId": "019a1b2c-2009-7abc-8000-111122223333",
    "sealed": "00112233445566778899aabb0102030405060708090a0b0c0d0e0f10111213141516a1a2a3a4a5a6a7a8a9aaabacadaeafb0"
  },
  "attempt": 1
}

// 上行（GCM 验签失败）
{"messageId":"019a1b2c-2009-7000-8000-000000000001","occurredAt":"2026-12-01T10:18:00Z","status":"FAILED","errorCode":"INVALID_SEALED_INPUT","output":{}}

// 上行（解密通过并下发 UART 0x11 后，缺锁控用户表回读时）
{"messageId":"019a1b2c-2009-7000-8000-000000000002","occurredAt":"2026-12-01T10:18:01Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```

#### C10：`registerCardUser`（登记卡用户 — 强制 AES-GCM 密文）
```json
// 下行（与 C09 相同加密结构，解密明文第 3 字节 type=2、第 4..7 字节为 4B 卡号）
{
  "targetDeviceKey": "jg_m01_lock_01",
  "commandKey": "registerCardUser",
  "input": {
    "requestId": "019a1b2c-2010-7abc-8000-444455556666",
    "sealed": "aabbccddeeff0011223344550102030405060708090a0b0c0d0e0f10111213141516b0afaeadaaabaaa9a8a7a6a5a4a3a2a1"
  },
  "attempt": 1
}

// 上行终态（解密通过并下发 UART 0x11 后，缺专用完成回执时）
{"messageId":"019a1b2c-2010-7000-8000-000000000002","occurredAt":"2026-12-01T10:19:01Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```
*(注：上例中 `sealed` 为占位示意串，实际联调须由 `sealed_user.py` 生成严格合法的 100 位 `[0-9a-fA-F]` 十六进制密文。)*

#### C11：`removePasswordUser`（删除密码用户）
```json
// 下行（userId: 0..254）
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"removePasswordUser","input":{"userId":3},"attempt":1}

// 上行终态（缺专用完成回执时）
{"messageId":"019a1b2c-2011-7000-8000-000000000002","occurredAt":"2026-12-01T10:20:01Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```

#### C12：`removeCardUser`（删除卡用户）
```json
// 下行（userId: 0..254）
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"removeCardUser","input":{"userId":4},"attempt":1}

// 上行终态（缺专用完成回执时）
{"messageId":"019a1b2c-2012-7000-8000-000000000002","occurredAt":"2026-12-01T10:21:01Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```

#### C13：`setLockTime`（锁控板授时 — 取 `commandId` UTC 时间 + 配置时区偏移）
```json
// 下行
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"setLockTime","input":{},"attempt":1}

// 上行终态（收到正 A2 且后续锁控心跳 UTC 误差 <= 2s 后）
{"messageId":"019a1b2c-2013-7000-8000-000000000002","occurredAt":"2026-12-01T10:22:02Z","status":"SUCCESS","output":{}}
```

#### C14：`readFirmwareVersion`（读取固件版本 — 同步只读）
```json
// 下行
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"readFirmwareVersion","input":{},"attempt":1}

// 上行回复（3s 内存在有效锁控心跳）
{"messageId":"019a1b2c-2014-7000-8000-000000000001","occurredAt":"2026-12-01T10:23:00Z","status":"SUCCESS","output":{"networkVersion":"2.2.0-dev","controllerVersion":14}}

// 上行回复（超过 3s 未收到锁控心跳）
{"messageId":"019a1b2c-2014-7000-8000-000000000002","occurredAt":"2026-12-01T10:23:00Z","status":"FAILED","errorCode":"STATE_UNAVAILABLE","output":{}}
```

#### C15：`restoreFactory`（锁控板恢复出厂 — 仅发 UART 0x08，不清除网口板凭据与队列）
```json
// 下行
{"targetDeviceKey":"jg_m01_lock_01","commandKey":"restoreFactory","input":{},"attempt":1}

// 上行终态（缺专用完成回执时）
{"messageId":"019a1b2c-2015-7000-8000-000000000002","occurredAt":"2026-12-01T10:24:01Z","status":"FAILED","errorCode":"EXECUTION_RESULT_UNKNOWN","output":{}}
```

---

## 附录 C：独立外发自包含 JSON 模板全文

以下 JSON 与仓库源文件逐字节对齐，便于将本套 Markdown 文档脱离 Git 单独发送给嵌入式开发工程师或测试工程师时直接查阅/导入。

### C.1 完整属性与事件物模型（对应 `models/jg_m01_tamper_notice.json`）

```json
{
  "properties": [
    {
      "propertyKey": "online",
      "name": "固件上线状态",
      "accessType": "REPORT",
      "dataType": "SWITCH",
      "onLabel": "在线",
      "offLabel": "离线",
      "sortOrder": 0
    },
    {
      "propertyKey": "doorOpen",
      "name": "门磁开启",
      "accessType": "REPORT",
      "dataType": "SWITCH",
      "onLabel": "开",
      "offLabel": "关",
      "sortOrder": 1
    },
    {
      "propertyKey": "unlockCount",
      "name": "锁控板开锁计数",
      "accessType": "REPORT",
      "dataType": "NUMBER",
      "unit": "次",
      "decimalPlaces": 0,
      "minimumValue": 0,
      "maximumValue": 4294967295,
      "sortOrder": 2
    },
    {
      "propertyKey": "bleConnected",
      "name": "记录时蓝牙连接",
      "accessType": "REPORT",
      "dataType": "SWITCH",
      "onLabel": "连接",
      "offLabel": "断开",
      "sortOrder": 3
    },
    {
      "propertyKey": "abnormalOpenNotice",
      "name": "异常开门发生信号",
      "accessType": "REPORT",
      "dataType": "NUMBER",
      "decimalPlaces": 0,
      "minimumValue": 0,
      "maximumValue": 1,
      "sortOrder": 4
    },
    {
      "propertyKey": "passwordTrialNotice",
      "name": "密码试错告警发生信号",
      "accessType": "REPORT",
      "dataType": "NUMBER",
      "decimalPlaces": 0,
      "minimumValue": 0,
      "maximumValue": 1,
      "sortOrder": 5
    },
    {
      "propertyKey": "tamperNotice",
      "name": "防拆发生通知（不表示持续状态）",
      "accessType": "REPORT",
      "dataType": "NUMBER",
      "decimalPlaces": 0,
      "minimumValue": 0,
      "maximumValue": 1,
      "sortOrder": 6
    }
  ],
  "events": [
    {
      "eventKey": "doorChanged",
      "name": "门磁变化",
      "level": "INFO",
      "sortOrder": 0,
      "parameters": [
        { "parameterKey": "sourceRecordId", "name": "来源记录标识", "dataType": "TEXT", "required": true, "sortOrder": 0 },
        { "parameterKey": "doorOpen", "name": "记录时门磁开启", "dataType": "SWITCH", "required": true, "sortOrder": 1 },
        { "parameterKey": "rawRecordType", "name": "原记录类型", "dataType": "NUMBER", "required": false, "sortOrder": 2 },
        { "parameterKey": "unlockCount", "name": "锁控板开锁计数", "dataType": "NUMBER", "required": false, "sortOrder": 3 },
        { "parameterKey": "bleConnected", "name": "记录时蓝牙连接", "dataType": "SWITCH", "required": false, "sortOrder": 4 }
      ]
    },
    {
      "eventKey": "unlockRecord",
      "name": "开锁记录",
      "level": "INFO",
      "sortOrder": 1,
      "parameters": [
        { "parameterKey": "sourceRecordId", "name": "来源记录标识", "dataType": "TEXT", "required": true, "sortOrder": 0 },
        { "parameterKey": "doorOpen", "name": "记录时门磁开启", "dataType": "SWITCH", "required": true, "sortOrder": 1 },
        { "parameterKey": "rawRecordType", "name": "原记录类型", "dataType": "NUMBER", "required": true, "sortOrder": 2 },
        { "parameterKey": "unlockCount", "name": "锁控板开锁计数", "dataType": "NUMBER", "required": true, "sortOrder": 3 },
        { "parameterKey": "bleConnected", "name": "记录时蓝牙连接", "dataType": "SWITCH", "required": false, "sortOrder": 4 },
        { "parameterKey": "method", "name": "开锁方式", "dataType": "ENUM", "required": true, "enumOptions": ["REMOTE", "DYNAMIC_PASSWORD", "LOCAL_PASSWORD", "MF_CARD"], "sortOrder": 5 },
        { "parameterKey": "passwordIndex", "name": "密码编号", "dataType": "NUMBER", "required": false, "sortOrder": 6 },
        { "parameterKey": "cardUid", "name": "卡标识", "dataType": "TEXT", "required": false, "sortOrder": 7 }
      ]
    },
    {
      "eventKey": "abnormalOpen",
      "name": "异常开门",
      "level": "WARNING",
      "sortOrder": 2,
      "parameters": [
        { "parameterKey": "sourceRecordId", "name": "来源记录标识", "dataType": "TEXT", "required": true, "sortOrder": 0 },
        { "parameterKey": "doorOpen", "name": "记录时门磁开启", "dataType": "SWITCH", "required": true, "sortOrder": 1 },
        { "parameterKey": "rawRecordType", "name": "原记录类型", "dataType": "NUMBER", "required": true, "sortOrder": 2 },
        { "parameterKey": "unlockCount", "name": "锁控板开锁计数", "dataType": "NUMBER", "required": true, "sortOrder": 3 },
        { "parameterKey": "bleConnected", "name": "记录时蓝牙连接", "dataType": "SWITCH", "required": false, "sortOrder": 4 }
      ]
    },
    {
      "eventKey": "passwordTrialLimit",
      "name": "密码试错5次",
      "level": "WARNING",
      "sortOrder": 3,
      "parameters": [
        { "parameterKey": "sourceRecordId", "name": "来源记录标识", "dataType": "TEXT", "required": true, "sortOrder": 0 },
        { "parameterKey": "doorOpen", "name": "记录时门磁开启", "dataType": "SWITCH", "required": true, "sortOrder": 1 },
        { "parameterKey": "rawRecordType", "name": "原记录类型", "dataType": "NUMBER", "required": true, "sortOrder": 2 },
        { "parameterKey": "unlockCount", "name": "锁控板开锁计数", "dataType": "NUMBER", "required": true, "sortOrder": 3 },
        { "parameterKey": "bleConnected", "name": "记录时蓝牙连接", "dataType": "SWITCH", "required": false, "sortOrder": 4 }
      ]
    },
    {
      "eventKey": "tamperNotice",
      "name": "防拆发生通知",
      "level": "WARNING",
      "sortOrder": 4,
      "parameters": [
        { "parameterKey": "sourceRecordId", "name": "来源记录标识", "dataType": "TEXT", "required": true, "sortOrder": 0 },
        { "parameterKey": "rawPath", "name": "锁控原始Path", "dataType": "NUMBER", "required": true, "sortOrder": 1 },
        { "parameterKey": "rawState", "name": "锁控原始Sta", "dataType": "NUMBER", "required": true, "sortOrder": 2 },
        { "parameterKey": "unlockCount", "name": "锁控开锁计数", "dataType": "NUMBER", "required": true, "sortOrder": 3 }
      ]
    }
  ]
}
```

### C.2 完整 15 命令物模型（对应 `models/jg_m01_full_commands.json`）

```json
{
  "commands": [
    {
      "commandKey": "readDoorState",
      "name": "读取门磁状态",
      "description": "读取当前消抖且未过期的门磁；未知时FAILED/STATE_UNAVAILABLE。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{\"doorOpen\":{\"type\":\"boolean\"}},\"required\":[\"doorOpen\"],\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 0
    },
    {
      "commandKey": "openLock",
      "name": "远程开锁",
      "description": "新开发固件专用：先持久去重再发送UART02。ACK表示已接收；只有新Path1开锁发生形成SUCCESS及独立unlockRecord。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{\"unlockCount\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":4294967295}},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 1
    },
    {
      "commandKey": "closeLock",
      "name": "关锁",
      "description": "UART02关锁字节0。缺少可靠锁舌反馈时保持ACK，由平台超时；门关闭不等于锁舌已锁闭。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 2
    },
    {
      "commandKey": "readRelockDelay",
      "name": "读取回锁时间",
      "description": "UART09查询；只在收到专用查询回复后返回实际秒数。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{\"seconds\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255}},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 3
    },
    {
      "commandKey": "setRelockDelay",
      "name": "设置回锁时间",
      "description": "UART09设置；平台负责业务范围规则，固件按UART单字节编码并等待实际读回，不以ACK代替完成。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{\"seconds\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255}},\"required\":[\"seconds\"],\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 4
    },
    {
      "commandKey": "cancelLockAlarm",
      "name": "取消锁控板报警",
      "description": "UART0A参数02；不自动清除平台告警实例，不将通用ACK作为解除证据。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 5
    },
    {
      "commandKey": "setBuzzer",
      "name": "设置蜂鸣器",
      "description": "UART04；固件不维护操作允许名单，operation按UART单字节编码，执行结果如实回传。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{\"operation\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255}},\"required\":[\"operation\"],\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 6
    },
    {
      "commandKey": "playVoice",
      "name": "播放语音",
      "description": "UART07；固件不维护语音编号允许名单，voiceId按UART单字节编码，未知编号的控制器结果如实回传。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{\"voiceId\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255}},\"required\":[\"voiceId\"],\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 7
    },
    {
      "commandKey": "registerPasswordUser",
      "name": "登记密码用户",
      "description": "仅接受本机辅助工具产生的AES-GCM密文，绑定当前项目、设备和客户端requestId（独立于后台commandId）；禁止填入明文密码。用户编号0～254，日期/周时段由固件解密后校验。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{\"requestId\":{\"type\":\"string\",\"pattern\":\"^[0-9a-f]{8}-[0-9a-f]{4}-7[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$\"},\"sealed\":{\"type\":\"string\",\"pattern\":\"^[0-9a-fA-F]{100}$\"}},\"required\":[\"requestId\",\"sealed\"],\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 8
    },
    {
      "commandKey": "registerCardUser",
      "name": "登记卡用户",
      "description": "仅接受绑定项目、设备和客户端requestId（独立于后台commandId）的AES-GCM密文；卡号原线序4字节，不向普通命令输入卡号。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{\"requestId\":{\"type\":\"string\",\"pattern\":\"^[0-9a-f]{8}-[0-9a-f]{4}-7[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$\"},\"sealed\":{\"type\":\"string\",\"pattern\":\"^[0-9a-fA-F]{100}$\"}},\"required\":[\"requestId\",\"sealed\"],\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 9
    },
    {
      "commandKey": "removePasswordUser",
      "name": "删除密码用户",
      "description": "UART12密码类型1及显式编号；没有动作终态反馈时保持ACK。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{\"userId\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":254}},\"required\":[\"userId\"],\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 10
    },
    {
      "commandKey": "removeCardUser",
      "name": "删除卡用户",
      "description": "UART12卡类型2及显式编号；已实现命令默认执行，控制器应答与物理结果分别记录。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{\"userId\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":254}},\"required\":[\"userId\"],\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 11
    },
    {
      "commandKey": "setLockTime",
      "name": "锁控板授时",
      "description": "使用可信UTC的commandId时间及显式锁控时区偏移形成UART03六字节；相同ID保持原计划，无可信时间不执行。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 12
    },
    {
      "commandKey": "readFirmwareVersion",
      "name": "读取固件版本",
      "description": "网络固件版本和3秒内锁控心跳原始版本字节；不拿编译日期或旧缓存替代当前来源。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{\"networkVersion\":{\"type\":\"string\"},\"controllerVersion\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255}},\"required\":[\"networkVersion\",\"controllerVersion\"],\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 13
    },
    {
      "commandKey": "restoreFactory",
      "name": "锁控板恢复出厂",
      "description": "UART08参数1，可能删除锁控板权限。保留网口设备身份及去重/未入库记录；通用ACK不能证明恢复完成。",
      "inputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "outputSchema": "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}",
      "timeoutSeconds": 10,
      "sortOrder": 14
    }
  ]
}
```

### C.3 告警规则模板（对应 `models/jg_m01_*_alarm.template.json`）

```json
// 1) 平台连接中断告警（jg_m01_connection_alarm.template.json）
{
  "name": "JG-M01平台连接中断",
  "alarmType": "DeviceOffline",
  "deviceId": null,
  "propertyKey": "platformConnectionOnline",
  "triggerOperator": "EQ",
  "triggerThreshold": 0,
  "triggerDurationSeconds": 0,
  "clearOperator": "EQ",
  "clearThreshold": 1,
  "clearDurationSeconds": 0,
  "severity": "MAJOR",
  "enabled": false,
  "version": 0
}

// 2) 防拆发生通知告警（jg_m01_tamper_alarm.template.json）
{
  "name": "JG-M01防拆发生通知",
  "alarmType": "LockTamperNotice",
  "deviceId": null,
  "propertyKey": "tamperNotice",
  "triggerOperator": "EQ",
  "triggerThreshold": 1,
  "triggerDurationSeconds": 0,
  "clearOperator": "LT",
  "clearThreshold": 0,
  "clearDurationSeconds": 0,
  "severity": "WARNING",
  "enabled": false,
  "version": 0
}
```

### C.4 外部依赖锁文件（对应 `dependencies.lock.json`）

```json
{
  "bearssl": {
    "repository": "https://www.bearssl.org/git/BearSSL",
    "commit": "7bea48e5e850ab4cafbe68d3765cdaba13a86d6f",
    "license": "MIT",
    "profile": "TLS1.2 ECDHE-ECDSA P-256 AES-128-GCM SHA-256",
    "automaticRandomSources": false,
    "automaticSystemTime": false
  },
  "board": "JG-M01_NET_V0.4 / AT32F415CBT7 / CH395 UART",
  "compiler": "ARMCC 5.06 update 6 build 750",
  "flash": { "start": "0x08002000", "maximumBytes": 55296 },
  "nativeV2": {
    "layout": "layouts/jg_m01_native_v2.json",
    "applicationMaximumBytes": 65536,
    "originalLayoutCompatible": false,
    "requiresPinnedBootAbi": true,
    "platformAutomaticOtaQualified": false
  },
  "inflate": {
    "repository": "https://github.com/madler/zlib",
    "tag": "v1.3.1",
    "license": "zlib",
    "alteredVersion": true,
    "provenance": "third_party/puff/provenance.json",
    "windowBytes": 8192
  },
  "ram": { "start": "0x20000000", "maximumBytes": 32768 },
  "qualification": "Jagonzn native development components; full board integration, maintenance and hardware acceptance pending"
}
```
