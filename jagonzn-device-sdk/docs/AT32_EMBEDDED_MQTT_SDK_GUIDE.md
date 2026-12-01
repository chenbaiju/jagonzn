---
aliases:
  - AT32 智能锁嵌入式 MQTT SDK 开发与接入指南
tags:
  - device-sdk
  - smart-lock
  - mqtt
  - handoff
audience: embedded-firmware-engineer
status: active
last_updated: 2026-12-01
---

# 安智云（jagonzn-service）智能锁设备端 MQTT SDK 开发与接入指南（AT32 / JG-M01）

> **适用对象**：嵌入式固件开发工程师。
> **角色与分工**：平台侧的设备类型创建、物模型定义、不可变版本发布、设备账号签发及告警规则配置均由平台软件侧负责（平台侧建模与联调测试操作另见 [平台侧设备建模与测试联调指南](AT32_PLATFORM_MODEL_AND_QA_GUIDE.md)）。本文站在安智云（`jagonzn-service`）平台侧，明确告知设备端固件**如何通过 MQTT + TLS 接入平台、如何定义并编解码属性/事件/告警信号/指令，以及如何复用或移植现有 AT32（JG-M01）C SDK 源码**。
> **详细附录**：全部 77 个源码文件逐文件职责表、5 个事件与 15 个命令的完整 JSON 报文样例及单文件外发自包含 JSON 模板见 [AT32 SDK 详细参考附录](AT32_EMBEDDED_SDK_REFERENCE_APPENDIX.md)；Windows 下完整编译与 J-Link/Keil 烧录步骤见 [AT32 Windows 编译与烧录完整指南](AT32_WINDOWS_FLASHING_GUIDE.md)。
>
> **权威协议基线**：公共设备接入规范遵循安智云（`jagonzn-service`）设备接入指南（`DEVICE_INTEGRATION_GUIDE`）、事件历史合同（`DEVICE_EVENT_HISTORY`）、设备运行日志规范（`ADR0366`）与认证设备授时规范（`ADR0367`）。

---

## 1. 系统架构与交付边界

### 1.1 通信拓扑（以 JG-M01 网口智能锁为例）

```mermaid
flowchart LR
    subgraph Platform["安智云平台侧（jagonzn-service，软件团队维护）"]
        EMQX["EMQX Broker\n(TLS 1.2+ / MQTT 3.1.1)"]
        Core["平台接入 / 物模型 / 指令 / 告警 / 事件引擎"]
        EMQX <--> Core
    end

    subgraph NetBoard["网口通信板（AT32F415CBT7，本 SDK 运行位置）"]
        TLS["BearSSL TLS 1.2\n+ MQTT 协议栈"]
        Biz["锁具业务运行时\n(属性/事件/命令/Flash持久队列)"]
        CH395["CH395 以太网芯片\n(USART2 PA2/PA3 57600bps)"]
        Door["门磁 GPIO\n(PB3 消抖采样)"]
        TLS <--> CH395
        TLS <--> Biz
        Door --> Biz
    end

    subgraph LockBoard["锁控 / 蓝牙主控板（独立板卡）"]
        Motor["电机 / 密码 / MF卡 / 语音 / 外壳防拆开关"]
    end

    CH395 <-->|"TCP + TLS 1.2 (MQTT 3.1.1)"| EMQX
    Biz <-->|"USART1 PB6/PB7 19200bps\n55 AA 帧协议"| LockBoard
```

### 1.2 嵌入式开发与平台软件的职责边界

| 阶段 | 平台软件负责人交付给您的内容 | 嵌入式工程师需要实现与验证的内容 |
| --- | --- | --- |
| **接入准备** | `brokerHost`、`brokerPort`、服务端信任的 **CA 根证书**（或 P-256 信任锚）、`projectKey`、`deviceKey`、`accessToken`（或双秘密模式下的完整 `projectSecret`）、已发布的 `modelVersion`（如 `1.1.0`） | 将配置与密钥安全写入设备存储（严禁明文打印到串口日志），建立带证书与主机名校验的 TLS 1.2 连接 |
| **状态与报警上报** | 平台已预建属性模型、事件模型与告警规则（离线、异常开门、密码试错、防拆） | 按约定 Topic 与 JSON 信封上报属性快照（含发生信号 `1`）与独立业务事件；掉线缓存到 Flash，联网后保原 ID 补报并按平台业务回执清理 |
| **指令执行** | 平台下发带唯一 `commandId`（UUIDv7）的指令报文，校验入参并跟踪三态终态 | 订阅下行 Topic，按 `commandId` 持久化去重；先回 `ACK`，依据**真实硬件观测反馈**回 `SUCCESS` 或 `FAILED`（绝不把串口 ACK 伪造成物理成功） |

---

## 2. MQTT 3.1.1 + TLS 1.2+ 接入规范

### 2.1 传输层与 TLS 安全硬要求

1. **协议版本**：MQTT **3.1.1**（`Protocol Level = 4`），运行在 **TLS 1.2+** 之上；生产与联调环境不得关闭 TLS。
2. **证书与主机名校验（强制）**：
   - 设备必须校验服务端证书链、证书有效期（需可信 UTC 时钟）与主机名/SNI，禁止跳过校验或信任任意自签名证书。
   - 现有 AT32 参考实现见 `jagonzn-device-sdk/at32/src/jagonzn_bearssl_profile.c`：采用 BearSSL 固定密码套件 `TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256`（P-256 / ECDSA / SHA-256 / AES-128-GCM），单连接静态 TLS 缓冲仅 `2048 B`。若您改用其他 MCU/TLS 库（如 mbedTLS），允许协商其他标准 TLS 1.2+ 强套件，但必须保持完整 X.509 链、时间与 SNI 校验。
3. **身份等级**：智能锁采用 **Token-over-TLS**（单向验证服务端证书 + MQTT 用户名密码鉴权），不要求设备端 mTLS 客户端证书。

### 2.2 MQTT 认证凭据（平台同时支持两种模式）

平台 EMQX 认证回调同时兼容以下两种 MQTT CONNECT 鉴权写法（均校验同一套设备密钥与权限）：

| 认证模式 | MQTT `Username` | MQTT `Password` | 适用场景 |
| --- | --- | --- | --- |
| **模式 A（标准模式，当前 AT32 SDK 实装）** | `{projectKey}/{deviceKey}` | `{accessToken}`（64 位小写十六进制 `[0-9a-f]{64}`） | 直接复用 `jagonzn_mqtt.c` 时优先使用 |
| **模式 B（Console 双秘密导出模式）** | `{accessToken}`（64 位小写十六进制） | `{projectSecret}`（平台控制台导出的完整项目密钥） | 消费控制台导出的“2 个认证秘密 + 2 个公开路由”配置时使用 |

**重要说明**：
- **无论选择模式 A 还是模式 B，所有 MQTT Topic 中的 `{projectKey}` 与 `{deviceKey}` 始终是公开路由标识**，绝不能把 `projectSecret` 或 `accessToken` 拼进 Topic。
- **`Client ID` 规则**：长度 `1..64`，仅允许可见 ASCII 字符（`0x21..0x7E`），同一设备建议使用稳定唯一值（如设备键或芯片/MAC 派生值）。平台认证层会自动在 Broker 侧执行会话隔离覆写，防止跨租户/跨设备冲突。
- **`Clean Session` 与 `Keep-Alive`**：
  - 当前 AT32 参考客户端使用 `Clean Session = 1`（连接后立即重新订阅 `down/#`）、`Keep-Alive = 30s`（空闲 `10s` 发送 `PINGREQ`，等待 `PINGRESP` 超时 `10s` 判定断链）。
  - 断线重连请使用**退避间隔**（如 `3s` 起步，可逐步退避并加随机抖动），并在芯片侧**轮换 TCP 动态源端口**（参考 `jagonzn-device-sdk/at32/src/jagonzn_network_port.h`，在 `0xC000..0xFFFF` 轮换，避免复用服务端 `TIME_WAIT` 四元组导致假死）。

### 2.3 ACL 方向隔离与 QoS 规范

- **统一 Topic 命名空间**：`tc/v1/{projectKey}/{deviceKey}/{direction}/...`
  - `{projectKey}` 与 `{deviceKey}` 字符集均为 `[A-Za-z0-9][A-Za-z0-9_-]{0,63}`。
- **严格上下行隔离（EMQX ACL 强制拦截）**：
  - 设备 **只允许向 `.../up/...` 发布（PUBLISH）**；
  - 设备 **只允许订阅（SUBSCRIBE）`.../down/...`**；
  - 跨设备/跨项目 Topic 或反方向操作会被 Broker 直接拒绝。
- **QoS 与 Retained 铁律**：
  - 所有业务上行/下行统一使用 **QoS 1** 且 **`retained = false`**。
  - 若设备类型未定义自定义 `DATA` 流（JG-M01 即属此类），上线后只需一次性订阅 `tc/v1/{projectKey}/{deviceKey}/down/#`（QoS 1）即可接收全部下行通道；需等待 `SUBACK` 返回 `0x01` 后才将设备置为业务在线态。

### 2.4 可选：一型一密动态注册（工厂量产场景）

若产线无法逐台预写 `accessToken`，可在设备首次激活时通过 HTTPS 调用动态注册接口换取一次性 `accessToken`：

- **接口**：`POST https://{apiHost}/api/v1/emqx/register`
- **请求 JSON**：
  ```json
  {
    "projectKey": "your_project_key",
    "productKey": "your_product_key",
    "productSecret": "your_product_secret",
    "deviceKey": "lock_sn_0001"
  }
  ```
- **返回**：成功返回本设备唯一且仅展示一次的 `accessToken`（64 位小写 hex）。设备端必须**立即持久化保存**到受保护 Flash 区域，后续均走常规 MQTT 鉴权，严禁每次重启都重复调用注册。

---

## 3. 设备端必须遵守的 6 条平台通信铁律

在动手写 SDK 之前，请务必把以下 6 条约束作为固件不变量落实：

1. **`messageId` 必须为标准 UUIDv7（小写 36 字符）**：
   - 格式：`xxxxxxxx-xxxx-7xxx-[89ab]xxx-xxxxxxxxxxxx`，前 48 bit 为 Unix 毫秒时间戳，版本位 `0x7`，变体位 `0b10`，其余位来自密码学随机源（参考 `jagonzn-device-sdk/at32/src/jagonzn_client.c`）。
   - 严禁使用固定值、简单递增整数或非 v7 UUID，否则平台事件/回执通道会直接拒收。
2. **时间戳 `occurredAt` 必须为合法 RFC3339 UTC 且不能超前超过 5 分钟**：
   - 推荐固定 20 字节格式 `YYYY-MM-DDTHH:MM:SSZ`（如 `2026-12-01T10:30:00Z`）。
   - 平台允许迟到消息（离线补报），但**拒绝领先服务端接收时间超过 5 分钟**的消息。
   - **未校时保护**：若锁控板尚未授时（如内部 RTC 仍停留在出厂年份 2023 年），**严禁把设备接收时刻伪造成发生时间**上报实时业务事件；应走隔离证据通道（见 §4.6）或等待授时后再记新事件。
3. **断线重传必须原样保留业务身份，仅置位 MQTT `DUP`**：
   - 未收到 `PUBACK` 或业务确认回执前的重传，必须复用同一份 `messageId`、`occurredAt`、`modelVersion` 和 `payload/params`（尤其数值表达如 `1` 不要改成 `1.0`），仅将 MQTT 固定头 bit3（`DUP`）置 `1`（`0x32` → `0x3A`）。
   - 若同 `messageId` 但篡改了任意业务字段，平台会判定为 **409 重放冲突（30059）** 并直接丢弃进死信。
4. **`PUBACK` 不等于平台业务入库**：
   - MQTT QoS 1 的 `PUBACK` 仅说明 EMQX Broker 收到了报文；真正的数据库事务提交由异步消费者完成。
   - 对于不能丢失的开锁/告警记录，固件应先落盘 Flash，等收到平台 `down/uplink/receipt`（`status = "PERSISTED"`）后才删除本地记录；若回执丢失，用 `up/uplink/receipt/query` 主动补查。
5. **下行命令必须持久化去重，且严禁伪造物理成功**：
   - 收到 `down/command/{commandId}` 后，**先将 `commandId` + 参数摘要写入 Flash 日志，再发串口动作**；同一 `commandId` 跨重连/跨重启重投时，直接回传首次缓存结果，绝不重复驱动锁具。
   - `ACK` 仅表示网络板收到指令；只有获得可信的物理/专用协议反馈后才回 `SUCCESS`，无法确认结果的动作必须如实上报 `FAILED` + `errorCode = "EXECUTION_RESULT_UNKNOWN"`。
6. **零明文秘密外泄**：
   - 任何串口调试输出、`up/log` 运行日志、命令回复和事件参数中，均不得包含 `accessToken`、`projectSecret`、用户明文密码或原始卡号。使用完密钥缓冲后用 `volatile` 循环即时清零。

---

## 4. 上下行 Topic 全景与报文协议（Wire Contract）

所有 Topic 均以 `tc/v1/{projectKey}/{deviceKey}/` 为前缀。

### 4.1 Topic 总览表

| 方向 | Topic 后缀 | QoS / Retain | 用途 | 必选 / 可选 |
| --- | --- | --- | --- | --- |
| 上行 | `up/property/report` | QoS 1 / `false` | 上报设备最新属性快照与告警发生信号 | **必选** |
| 上行 | `up/event/{eventKey}` | QoS 1 / `false` | 上报独立业务事件（门磁变化、开锁记录、异常开门、密码试错、防拆） | **必选** |
| 下行 | `down/command/{commandId}` | QoS 1 / `false` | 接收平台下发的远程指令（`commandId` 为 36 字符 UUIDv7） | **必选** |
| 上行 | `up/command/{commandId}/reply` | QoS 1 / `false` | 回报指令 `ACK` / `SUCCESS` / `FAILED` | **必选** |
| 下行 | `down/property/set` | QoS 1 / `false` | 平台属性写入（JG-M01 属性全只读，可不启用） | 可选 |
| 上行 | `up/property/set/reply` | QoS 1 / `false` | 属性写入回执 | 可选 |
| 上行 | `up/uplink/receipt/query` | QoS 1 / `false` | 补查某条 `messageId` 是否已业务入库 | **推荐（可靠离线队列）** |
| 下行 | `down/uplink/receipt` | QoS 1 / `false` | 平台返回已持久化确认（`status = "PERSISTED"`） | **推荐（可靠离线队列）** |
| 上行 | `up/quarantine/report` | QoS 1 / `false` | 上报未校时/异常时间原始隔离条目（96B Hex） | 可选（双板未校时场景） |
| 上行 | `up/quarantine/receipt/query` | QoS 1 / `false` | 补查隔离条目是否已持久化 | 可选 |
| 下行 | `down/quarantine/receipt` | QoS 1 / `false` | 平台返回隔离条目持久化确认 | 可选 |
| 上行 | `up/log` | QoS 1 / `false` | 设备低频受认证运行诊断日志（ADR0366） | 可选 |
| 上行 / 下行 | `up/time/request` ↔ `down/time/reply` | QoS 1 / `false` | 平台认证授时（ADR0367，获取服务器 Unix 毫秒） | 可选 |

---

### 4.2 属性上报（`up/property/report`）

- **Topic**：`tc/v1/{projectKey}/{deviceKey}/up/property/report`
- **报文格式**：
  ```json
  {
    "messageId": "019a1b2c-3d4e-7f00-8123-456789abcdef",
    "modelVersion": "1.1.0",
    "occurredAt": "2026-12-01T10:30:00Z",
    "payload": {
      "online": true,
      "doorOpen": false,
      "unlockCount": 20,
      "bleConnected": false
    }
  }
  ```
- **固件编写要点**：
  1. `modelVersion` 必须与平台绑定的已发布版本严格一致（格式 `major.minor.patch`，每段 `0..65535`，无前导零）。
  2. **未知字段必须省略，禁止填 `null` / `false` / `0`**：例如刚上电门磁消抖尚未完成、或还未收到首帧锁控心跳时，周期心跳只发 `{"online":true}`，不要伪造 `doorOpen:false` 或 `unlockCount:0` 覆盖云端真实状态（参考 `jagonzn-device-sdk/at32/src/jagonzn_mqtt.c`）。
  3. 周期保活快照建议每 `30s` 上报一次当前可信状态。

---

### 4.3 独立事件上报（`up/event/{eventKey}`）

- **Topic**：`tc/v1/{projectKey}/{deviceKey}/up/event/{eventKey}`（严格 7 层，`eventKey` 匹配 `[A-Za-z0-9][A-Za-z0-9_-]{0,63}`）
- **严格封闭 4 字段信封**（禁止额外顶层字段、重复 JSON 键、尾随字节及 `null` 值；总长 ≤ 64 KiB）：
  ```json
  {
    "messageId": "019a1b2c-4100-7a12-9001-112233445566",
    "modelVersion": "1.1.0",
    "occurredAt": "2026-12-01T10:31:12Z",
    "params": {
      "sourceRecordId": "019a1b2c-40f0-7a12-8000-aabbccddeeff",
      "doorOpen": true,
      "rawRecordType": 14,
      "unlockCount": 21,
      "bleConnected": false,
      "method": "LOCAL_PASSWORD",
      "passwordIndex": 3
    }
  }
  ```
- **参数规则**：
  - `params` 仅允许该事件模型已声明的参数键；未定义的键或 `required` 字段缺失均会被平台拒绝。
  - 可选字段（如非卡开锁时的 `cardUid`）直接省略，禁止传 `null`。
  - 同一物理来源同时触发属性与事件时，共用同一个 `sourceRecordId`（UUIDv7），但每条 MQTT 消息各自使用不同的 `messageId`（UUIDv7）。

---

### 4.4 告警在设备端如何上报（重要概念对齐）

安智云（`jagonzn-service`）的**告警实例与告警消除由平台告警引擎统一托管**，设备端**没有**单独的 `up/alarm` Topic。对于智能锁，设备端采用**“发生信号属性 + 独立告警事件”双轨上报**：

1. **异常开门（Path 7 且门磁为开）**：
   - 发 `up/property/report`：`payload` 中附加 `"abnormalOpenNotice": 1`（供平台数值型告警规则立即触发告警）；
   - 同时发 `up/event/abnormalOpen`：记录完整发生上下文进入事件历史。
2. **密码试错 5 次（Path 6）**：
   - 发 `up/property/report`：`payload` 中附加 `"passwordTrialNotice": 1`；
   - 同时发 `up/event/passwordTrialLimit`。
3. **外壳防拆（Path 8 / Sta 1）**：
   - 发 `up/property/report`：`payload` 为 `{"tamperNotice": 1}`；
   - 同时发 `up/event/tamperNotice`：`params` 携带 `sourceRecordId`、`rawPath: 8`、`rawState: 1`、`unlockCount`。
4. **两条硬约束**：
   - **设备端只上报 `1`（表示发生瞬间），严禁自动补发 `0`**——这三项属性表达的是“发生通知”而非持续硬件状态，告警确认（ACK）与消除（CLEAR）由平台侧人员操作完成。
   - **设备离线告警**不需要设备端上报任何报文，平台根据连接状态属性 `platformConnectionOnline == 0` 自动触发。

---

### 4.5 下行命令接收与回复（`down/command/{commandId}` ↔ `up/command/{commandId}/reply`）

#### 下行命令报文
- **Topic**：`tc/v1/{projectKey}/{deviceKey}/down/command/{commandId}`（`commandId` 为平台生成的 UUIDv7）
- **Payload**：
  ```json
  {
    "targetDeviceKey": "jg_m01_lock_01",
    "commandKey": "setRelockDelay",
    "input": {
      "seconds": 5
    },
    "attempt": 1
  }
  ```
- **设备端入口校验**（参考 `jagonzn-device-sdk/at32/src/jagonzn_command.c`）：
  1. 校验 Topic 末尾 `commandId` 为合法 36 字符 UUIDv7；
  2. 校验 `targetDeviceKey` 与本机 `deviceKey` 完全一致；
  3. 校验无重复键、无未知顶层字段；`attempt`（若存在）为正整数；
  4. **新鲜度防重放**：从 `commandId`（UUIDv7 前 48 bit）提取平台签发时间 `issued_ms`，要求 `issued_ms > boot_ms` 且与当前设备时钟差不超过 `15s`（允许 `<= 1000ms` 时钟不确定度），过期指令直接回 `FAILED / COMMAND_EXPIRED`；
  5. **持久化去重**：查 Flash 命令日志，若 `commandId` 已存在且参数摘要一致，直接重发原结果不重复执行串口；若同 ID 参数摘要不一致，拒绝并回 `COMMAND_CONFLICT`。

#### 上行命令回复报文
- **Topic**：`tc/v1/{projectKey}/{deviceKey}/up/command/{commandId}/reply`
- **三态回复示例**：
  - **已受理（异步耗时指令先发）**：
    ```json
    {
      "messageId": "019a1b2c-5000-7000-8000-000000000001",
      "occurredAt": "2026-12-01T10:32:00Z",
      "status": "ACK",
      "output": {}
    }
    ```
  - **执行成功**：
    ```json
    {
      "messageId": "019a1b2c-5100-7000-8000-000000000002",
      "occurredAt": "2026-12-01T10:32:01Z",
      "status": "SUCCESS",
      "output": { "seconds": 5 }
    }
    ```
  - **执行失败 / 无法确认**：
    ```json
    {
      "messageId": "019a1b2c-5200-7000-8000-000000000003",
      "occurredAt": "2026-12-01T10:32:05Z",
      "status": "FAILED",
      "errorCode": "EXECUTION_RESULT_UNKNOWN",
      "output": {}
    }
    ```

#### 固件标准 `errorCode` 约定（来自 `jagonzn-device-sdk/at32/src/jagonzn_lock_runtime.c`）

| `errorCode` | 含义与触发条件 |
| --- | --- |
| `UNSUPPORTED_COMMAND` | 固件未实现该 `commandKey` |
| `INVALID_INPUT` | `input` 字段缺失、多余、类型错误或数值越界 |
| `INVALID_SEALED_INPUT` | 密码/卡登记密文格式错误、GCM 鉴权标签失败或类型字节不匹配 |
| `SEALED_REQUEST_EXPIRED` / `SEALED_REQUEST_REPLAY` | 密文绑定的 `requestId` 超时（>15s）或已重放 |
| `STATE_UNAVAILABLE` | 门磁未知、3s 内无有效锁控心跳、或开关锁前置门态不满足 |
| `TIME_UNAVAILABLE` | `setLockTime` 无法从 `commandId` 解析合法 UTC |
| `COMMAND_EXPIRED` | `commandId` 签发时间早于本次启动或超 15s 窗口 |
| `COMMAND_CONFLICT` | 同 `commandId` 但 `commandKey` 或入参摘要与历史记录不一致 |
| `CONTROLLER_BUSY` | 当前串口已有在途指令未结束（串行执行） |
| `COMMAND_CAPACITY` / `RECORD_CAPACITY` | Flash 命令日志或上行持久队列已满（背压保护） |
| `PERSISTENCE_UNAVAILABLE` | Flash 擦写或读回校验失败 |
| `PREVIOUS_OPEN_UNRESOLVED` | 上一次 `openLock` 仍处于 `UNKNOWN` 未人工对账，禁止盲目二次开锁 |
| `EXECUTION_RESULT_UNKNOWN` | 串口已发出但超时未收到专用确认帧（不伪造成功） |

---

### 4.6 密码 / 卡用户登记的 AES-GCM 端到端加密规范

为防止用户明文密码与卡号落入平台普通命令日志，`registerPasswordUser` 与 `registerCardUser` 的 `input` **禁止传明文**，固定为：
```json
{
  "requestId": "019a1b2c-6000-7abc-8def-0123456789ab",
  "sealed": "<100个十六进制字符，对应50字节二进制>"
}
```

设备端解密流程（参考 `jagonzn-device-sdk/at32/src/jagonzn_lock_seal.c` 与生成端 `jagonzn-device-sdk/at32/tools/sealed_user.py`）：

1. **双重防重放**：`requestId` 是调用方生成的独立 UUIDv7（不得等于平台 `commandId`），设备端需同时对 `commandId` 和 `requestId` 做 15s 新鲜度检查与 Flash 持久去重。
2. **密钥派生（HMAC-SHA256，32 字节 AES-256 密钥）**：
   - Key = 设备 `accessToken`（64 字节 ASCII 字符）；
   - Message = `"Jagonzn/JG-M01/command/v1"` + `projectKey` + `0x00` + `deviceKey` + `0x00` + `"sealed-user-key/v1"`。
3. **50 字节 `sealed` 切片**：
   - `sealed[0..11]`：**12 字节 GCM Nonce**；
   - `sealed[12..33]`：**22 字节密文**；
   - `sealed[34..49]`：**16 字节 GCM Auth Tag**。
4. **AAD（附加认证数据）**：
   - `"Jagonzn/JG-M01/user/v1"` + `requestId`（36 字节 ASCII）+ `commandKey`（`"registerPasswordUser"` 或 `"registerCardUser"`）。
5. **22 字节解密明文结构（直接对应锁控板 UART `0x11` 帧载荷）**：

| 字节偏移 | 长度 | 字段含义 | 校验约束 |
| --- | --- | --- | --- |
| `0` | 1 B | `userId` | `0..254` |
| `1` | 1 B | `enabled` | `0`（禁用）或 `1`（启用） |
| `2` | 1 B | `type` | `1` = 密码（必须匹配 `registerPasswordUser`）；`2` = 卡（必须匹配 `registerCardUser`） |
| `3..6` | 4 B | 密码或卡号 | 密码：`[3..5]` 为 24-bit 大端整数 `0..999999`（6 位数字密码），`[6]=0x00`；卡号：`[3..6]` 为 4 字节原始卡 UID |
| `7` | 1 B | `weekMask` | 星期有效掩码 `0..127`（bit0..6） |
| `8..11` | 4 B | `weekTime` | 起始时/分、结束时/分（时 `0..23`，分 `0..59`） |
| `12..21` | 10 B | `dateTime` | 起止年月日时分（年偏移 2000，全 0 表示不限制日期） |

解密校验通过后立刻下发 UART `0x11`，并在函数返回前用 `volatile` 擦除栈上的 `key`、`data`、`aes`、`gcm` 上下文。

---

### 4.7 可靠业务确认回执与未校时隔离协议

#### 1) 业务入库回执与补查（解决 PUBACK ≠ DB 入库）
- **平台主动下发**：每条属性/事件完成数据库事务提交后，平台向 `down/uplink/receipt` 下发：
  ```json
  {
    "messageId": "019a1b2c-4100-7a12-9001-112233445566",
    "modelVersion": "1.1.0",
    "kind": "EVENT",
    "status": "PERSISTED"
  }
  ```
- **设备主动补查**：若重连后本地队列条目尚未收到回执，向 `up/uplink/receipt/query` 发送：
  ```json
  {
    "messageId": "019a1b2c-4100-7a12-9001-112233445566",
    "modelVersion": "1.1.0",
    "kind": "EVENT"
  }
  ```
  - `kind` 仅允许 `"PROPERTY"` 或 `"EVENT"`；报文总长 ≤ 256 字节。
  - **只有当同一来源记录对应的全部关联消息都收到 `PERSISTED` 回执后，才允许从本地 Flash 持久队列中删除该来源**。

#### 2) 未校时隔离原件上报（可选，双板时钟失步场景）
当锁控板因断电未校时产生了历史记录（如原始 UTC 早于 `2024-01-01`），固件将其打包为 96 字节原始条目，不走实时事件通道，改走隔离证据通道（参考 `jagonzn-device-sdk/at32/src/jagonzn_quarantine.c`）：
- **上报 `up/quarantine/report`**：
  ```json
  {
    "version": 1,
    "modelVersion": "1.1.0",
    "identityDigest": "<64位hex设备身份域摘要>",
    "entryHex": "<192位hex，对应96字节原始Flash条目>",
    "entrySha256": "<64位hex，entryHex对应96字节的SHA256>"
  }
  ```
- **补查 `up/quarantine/receipt/query`**：携带 `version`、`sourceRecordId`、`modelVersion`、`identityDigest`、`entrySha256`。
- **回执 `down/quarantine/receipt`**：在补查 5 字段基础上增加 `"status": "PERSISTED"`；精确 6 字段全匹配后方可原子回收本地隔离页。

---

### 4.8 受认证运行日志（`up/log`）与平台认证授时（`up/time/request`）

1. **受认证运行日志（`up/log`，ADR0366）**：
   - 上报非敏感运行诊断（如 Flash 队列计数、UART 统计、栈水位），允许设备无 UTC 时 `occurredAt: null`；整包 ≤ 12,288 B，`entries` 1～8 条，单设备限流 `60 次/分钟`：
   ```json
   {
     "messageId": "019a1b2c-7000-7000-8000-000000000001",
     "bootId": "b0a7b733-456f-41de-b93d-08ce4a1c9891",
     "entries": [
       {
         "sequence": "1",
         "uptimeMs": "33369",
         "occurredAt": "2026-12-01T10:33:00Z",
         "level": "INFO",
         "component": "lock-runtime",
         "message": "main=0/339 archive=0/26 overflow=0/6 stackWritten=4832"
       }
     ]
   }
   ```
   - `sequence` / `uptimeMs` 须为非负十进制字符串；`level` ∈ `DEBUG|INFO|WARN|ERROR`；`component` 为 `1..32` 标识符；`message` ≤ 1024 B 且**严禁写入凭据、密码或原始业务载荷**。

2. **平台认证授时（`up/time/request` ↔ `down/time/reply`，ADR0367）**：
   - 适用于已建立 TLS 会话后的时间校准（单设备限流 `6 次/分钟`；注：TLS 握手前的初始时钟仍需 RTC 或外部签名授时提供）。
   - 请求 `up/time/request`（≤ 96 B）：`{"requestId":"<32位小写hex随机nonce>"}`
   - 响应 `down/time/reply`：`{"requestId":"<同nonce>","serverTimeMs":1796121000123,"resolutionMs":1}`
   - 客户端仅消费 `requestId` 匹配、本地单调时钟未回退且 `RTT <= 2000ms` 的样本，用中点时间 + `RTT/2 + 1ms` 误差界推进本地单调时钟，最长有效期 `10 分钟`。

---

## 5. JG-M01 智能锁完整物模型与板间串口映射手册

### 5.1 物模型属性清单（7 项，全部只读 `REPORT`）

> 模型源文件：`jagonzn-device-sdk/at32/models/jg_m01_tamper_notice.json`

| 序号 | `propertyKey` | 中文名 | 数据类型 | 范围 / 单位 | 固件采样与上报时机 |
| --- | --- | --- | --- | --- | --- |
| P01 | `online` | 固件上线状态 | `SWITCH` | `true` / `false` | MQTT 订阅完成后随周期快照报 `true` |
| P02 | `doorOpen` | 门磁开启 | `SWITCH` | `true`=开 / `false`=关 | PB3 消抖稳定后首次采样及开/关跳变时上报；未知省略 |
| P03 | `unlockCount` | 锁控板开锁计数 | `NUMBER` | `0..4294967295`（次） | 锁控心跳 `unlock_count` 首次有效、变化或伴随事件时上报 |
| P04 | `bleConnected` | 记录时蓝牙连接 | `SWITCH` | `true` / `false` | 锁控心跳/记录 `ble` 位（`0` / `1`） |
| P05 | `abnormalOpenNotice` | 异常开门发生信号 | `NUMBER` | `0..1`（固件只报 `1`） | Path 7 且门磁为开时附加 `1`，不自动清零 |
| P06 | `passwordTrialNotice` | 密码试错告警发生信号 | `NUMBER` | `0..1`（固件只报 `1`） | Path 6（试错 5 次）时附加 `1`，不自动清零 |
| P07 | `tamperNotice` | 防拆发生通知 | `NUMBER` | `0..1`（固件只报 `1`） | Path 8 / Sta 1 时上报 `1`，不自动清零 |

### 5.2 物模型事件清单（5 项，走 `up/event/{eventKey}`）

| 序号 | `eventKey` | 中文名 / 级别 | 唯一触发条件 | `params` 字段定义（标 `*` 为必填） |
| --- | --- | --- | --- | --- |
| E01 | `doorChanged` | 门磁变化 / `INFO` | 已知门磁状态发生开↔关跳变（首次采样不发事件） | `sourceRecordId*`(TEXT), `doorOpen*`(SWITCH), `rawRecordType`(NUMBER), `unlockCount`(NUMBER), `bleConnected`(SWITCH) |
| E02 | `unlockRecord` | 开锁记录 / `INFO` | Path 1/2/3/4 有效开锁记录（`rawRecordType` ∈ `10,11,12,14`） | `sourceRecordId*`(TEXT), `doorOpen*`(SWITCH), `rawRecordType*`(NUMBER), `unlockCount*`(NUMBER), `bleConnected`(SWITCH), `method*`(ENUM: `REMOTE`\|`DYNAMIC_PASSWORD`\|`LOCAL_PASSWORD`\|`MF_CARD`), `passwordIndex`(NUMBER, 仅密码开锁), `cardUid`(TEXT 8位大写HEX, 仅MF卡开锁) |
| E03 | `abnormalOpen` | 异常开门 / `WARNING` | Path 7 且记录时 `doorOpen = true`（`rawRecordType = 15`） | `sourceRecordId*`, `doorOpen*`, `rawRecordType*`, `unlockCount*`, `bleConnected` |
| E04 | `passwordTrialLimit` | 密码试错 5 次 / `WARNING` | Path 6（`rawRecordType = 13`） | 同 E03 |
| E05 | `tamperNotice` | 防拆发生通知 / `WARNING` | Path 8 / Sta 1 | `sourceRecordId*`(TEXT), `rawPath*`(8), `rawState*`(1), `unlockCount*`(NUMBER) |

### 5.3 下行命令清单（15 项，C01～C15，超时均 10s）

> 模型源文件：`jagonzn-device-sdk/at32/models/jg_m01_full_commands.json`；实现：`jagonzn-device-sdk/at32/src/jagonzn_lock_runtime.c`、`jagonzn-device-sdk/at32/src/jagonzn_lock_control.c`

| 编号 | `commandKey` | 功能 | UART 命令与载荷 | `input` Schema | `output` Schema | 确认方式与当前实机状态 |
| --- | --- | --- | --- | --- | --- | --- |
| C01 | `readDoorState` | 读取门磁状态 | 无（直接读本地消抖采样） | `{}` | `{"doorOpen":bool}` | 同步完成；**实机已通过** |
| C02 | `openLock` | 远程开锁 | `0x02` `[0x01, 0x01]` | `{}` | `{"unlockCount":u32}` | 启用 `TL_DOOR_CONFIRMATION`（JT808 式门关→发指令→9s 内门磁变开）**实机已通过**；默认模式物理开锁成功但缺 Path1 时报 UNKNOWN |
| C03 | `closeLock` | 关锁 | `0x02` `[0x01, 0x00]` | `{}` | `{}` | 门磁确认模式（门开→发指令→9s 内门磁变关）**实机已通过**；注意物理上无独立电机关锁动作（由关门贴合/自动回锁完成） |
| C04 | `readRelockDelay` | 读取回锁时间 | `0x09` `[0x00, 0x01, 0x00]` | `{}` | `{"seconds":0..255}` | 等待锁控回 `0x09`（1B 秒数）；**实机已通过** |
| C05 | `setRelockDelay` | 设置回锁时间 | `0x09` `[0x01, 0x01, sec]` | `{"seconds":0..255}` | `{}` | 收到正 `0xA2` 后自动补发一次只读 `0x09` 核对一致才回 `SUCCESS`；**实机已通过**（无历史 `taint` 前提下） |
| C06 | `cancelLockAlarm` | 取消锁控板报警 | `0x0A` `[0x02]` | `{}` | `{}` | 缺专用完成回执，实测报 `EXECUTION_RESULT_UNKNOWN` |
| C07 | `setBuzzer` | 设置蜂鸣器 | `0x04` `[operation]` | `{"operation":0..255}` | `{}` | 同上（无专用回执，单项测试无声音，报 UNKNOWN） |
| C08 | `playVoice` | 播放语音 | `0x07` `[voiceId]` | `{"voiceId":0..255}` | `{}` | 同上（无专用回执，单项测试无播报，报 UNKNOWN） |
| C09 | `registerPasswordUser` | 登记密码用户 | `0x11`（解密后 22B） | `{"requestId","sealed"}` | `{}` | AES-GCM 解密校验已通过；锁控板无用户表回读，实测报 UNKNOWN 且 201 槽位未生效（待锁控厂商协议确认） |
| C10 | `registerCardUser` | 登记卡用户 | `0x11`（解密后 22B） | `{"requestId","sealed"}` | `{}` | 代码与宿主测试通过；缺测试卡未实机测 |
| C11 | `removePasswordUser` | 删除密码用户 | `0x12` `[0x01, userId]` | `{"userId":0..254}` | `{}` | 无专用回执，实测报 UNKNOWN |
| C12 | `removeCardUser` | 删除卡用户 | `0x12` `[0x02, userId]` | `{"userId":0..254}` | `{}` | 代码与宿主测试通过；缺测试卡未实机测 |
| C13 | `setLockTime` | 锁控板授时 | `0x03`（6B：`yy-2000,M,D,h,m,s`） | `{}` | `{}` | 正 `0xA2` 后等待新心跳 UTC 吻合（±2s）回 `SUCCESS`；**实机已通过** |
| C14 | `readFirmwareVersion` | 读取固件版本 | 无（读 3s 内心跳 `version`） | `{}` | `{"networkVersion":str,"controllerVersion":u8}` | 同步完成；**实机已通过** |
| C15 | `restoreFactory` | 锁控板恢复出厂 | `0x08` `[0x01]` | `{}` | `{}` | 仅复位锁控板、保留网口身份与队列；因不可逆暂缓实机测 |

### 5.4 网口板 ↔ 锁控板串口协议（USART1 PB6/PB7，19200bps）

- **通用帧结构**（`jagonzn-device-sdk/at32/src/jagonzn_lock_uart.c`）：
  `[0x55] [0xAA] [Dir] [Cmd] [Len_L] [Len_H] [Payload (0..280B)] [Checksum]`
  - `Dir`：`0x02` = 网口板发往锁控板；`0x01` = 锁控板发往网口板；
  - `Checksum`：前面全部字节（含 `55 AA` 至 `Payload` 末尾）累加和低 8 位；
  - 帧内字节间隔超过 **50ms** 必须丢弃残帧，防止拼接错包。
- **网口板 → 锁控板周期心跳（`Cmd = 0x01`，每 1s 发送，16B 载荷）**：
  - `[0]`：`bit0=MQTT在线`, `bit1=门磁开启`；`[1..2]`：MAC 校验字节；`[3..8]`：6B MAC；`[9..12]`：服务器 IPv4；`[13..14]`：端口（小端）；`[15]`：网口固件版本字节（当前 `22`）。
- **锁控板 → 网口板心跳（`Cmd = 0x01`，22B 载荷）**：
  - `[0..3]` `unlock_count`（u32 小端）、`[4..7]` `utc`（u32 小端）、`[8]` `ble`（0/1）、`[9]` 低 4 位 `Path` / 高 4 位 `Sta`、`[10]` `password_index`、`[11..14]` `card[4]`（大端线序）、`[15..20]` `ble_mac[6]`、`[21]` `controller_version`。
- **`Path / Sta` 与业务事件映射表**：

| `Path` | `Sta` | 含义 | 本地 16B 记录类型 | 平台映射 |
| --- | --- | --- | --- | --- |
| `0` | `0` | 空闲心跳 | — | 更新 `unlockCount` / `bleConnected` 快照 |
| `1` | `1` | 远程开锁 | `11 (0x0B)` | `unlockRecord` (`method=REMOTE`) |
| `2` | `1` | 动态密码开锁 | `10 (0x0A)` | `unlockRecord` (`method=DYNAMIC_PASSWORD`, 带 `passwordIndex`) |
| `3` | `1` | 本地密码开锁 | `14 (0x0E)` | `unlockRecord` (`method=LOCAL_PASSWORD`, 带 `passwordIndex`) |
| `4` | `1` | MF 卡开锁 | `12 (0x0C)` | `unlockRecord` (`method=MF_CARD`, 带 `cardUid`) |
| `5` | `1` | 蓝牙路径 | 暂不转换 | **未定义业务合同**，仅在诊断计数 `tl_board_uart[13]` 统计 |
| `6` | `1` | 密码试错 5 次 | `13 (0x0D)` | `passwordTrialNotice=1` + `passwordTrialLimit` 事件 |
| `7` | `1` | 异常开门（须 `doorOpen=true`） | `15 (0x0F)` | `abnormalOpenNotice=1` + `abnormalOpen` 事件 |
| `8` | `1` | 外壳防拆发生 | 专有 `valid=4` | `tamperNotice=1` + `tamperNotice` 事件 |
| `8` | `2` | 未知子状态（疑与合壳相关） | 不生成业务事件 | 仅在诊断计数统计，**禁止臆测为防拆解除** |

---

## 6. 现有 AT32 SDK 源码架构、复用与移植指南

目录位置：`jagonzn-device-sdk/at32/`（共 `77` 个 `.c/.h` 文件，`6,158` 行纯 C99，无 `malloc`，无硬编码 IP 或本地绝对路径）。

### 6.1 源码三层模块地图

| 层级 | 文件清单 | 核心职责 | 复用建议 |
| --- | --- | --- | --- |
| **L1：平台协议与安全核心**（16 文件） | `jagonzn_mqtt.{h,c}`、`jagonzn_client.{h,c}`、`jagonzn_command.{h,c}`、`jagonzn_bearssl_profile.{h,c}`、`jagonzn_format.{h,c}`、`jagonzn_quarantine.{h,c}`、`jagonzn_signed_time.{h,c}`、`jagonzn_network_port.h`、`jagonzn_cycle_clock.h` | MQTT 3.1.1 编码/拆帧、TLS 1.2 客户端状态机、UUIDv7 生成与解析、单在途 QoS1 重传、命令 JSON 子集解析与回执、业务/隔离回执匹配 | **直接复用**（跨芯片/跨模组通用，只依赖 BearSSL） |
| **L2：锁具业务与持久化引擎**（18 文件） | `jagonzn_lock_runtime.{h,c}`、`jagonzn_lock_control.{h,c}`、`jagonzn_lock_uplink.{h,c}`、`jagonzn_lock_uart.{h,c}`、`jagonzn_lock_seal.{h,c}`、`jagonzn_lock_journal.{h,c}`、`jagonzn_lock_outbox.{h,c}`、`jagonzn_door.{h,c}`、`jagonzn_storage_layout.h` | 15 项命令状态机、AES-GCM 用户密文解封、`55 AA` 串口收发、门磁消抖、双页掉电安全命令日志（15 槽）与三银行上行队列（主/隔离/溢出各 9 槽） | **JG-M01 直接复用；新锁具按自身串口协议替换 `uart/control` 模块** |
| **L3：AT32F415 板级适配与保护启动**（43 文件） | `jagonzn_board_main.c`、`jagonzn_board_port.{h,c}`、`jagonzn_board_boot.h`、`jagonzn_board_protected_boot.c`、`jagonzn_boot_*.{h,c}`、`jagonzn_bootstrap.{h,c}`、`jagonzn_config_*.{h,c}`、`jagonzn_early_*.{h,c}`、`jagonzn_entropy_state.{h,c}`、`jagonzn_long_config.{h,c}`、`jagonzn_seed_*.{h,c}`、`jagonzn_slib_material.{h,c}`、`jagonzn_startup_session.{h,c}`、`jagonzn_time_ch395.{h,c}`、`jagonzn_time_http.{h,c}`、`jagonzn_upgrade.{h,c}`、`jagonzn_network_ip.h`、`jagonzn_stack_watermark.h` | AT32F415 外设初始化（USART1/2、PB3、DWT、IWDG、内部 Flash）、CH395 驱动桥接、sLib + 低级 FAP 保护配置恢复、自主启动签名授时、Bootloader 流式解压升级（依赖 `third_party/puff/`） | **仅 AT32F415 + CH395 原板复用；新硬件直接按芯片 SDK 重写 BSP 与配置存储** |

### 6.2 移植到新 MCU 或新通信模组（Wi-Fi / 4G / 新以太网）的最短路径

如果您不沿用 CH395 或更换了更高容量的 MCU，只需要保留 **L1 + L2**，替换 4 个极简接口即可：

1. **网络传输回调 `tl_transport`**（`jagonzn-device-sdk/at32/src/jagonzn_client.h`）：
   ```c
   typedef struct {
       /* 非阻塞 TCP 收发：>0 为实际收发字节数，0 表示稍后重试，-1 表示连接已断开 */
       int (*send)(const unsigned char *data, size_t size);
       int (*receive)(unsigned char *data, size_t size);
   } tl_transport;
   ```
   - TCP 建链后调用 `tl_client_connected(ticks)`；主循环周期调用 `tl_client_poll(&transport, ticks)`；断链后调用 `tl_client_disconnected()`。
2. **时钟与随机源**：
   - 在 `tl_client_init(&cfg, ticks)` 时注入可信 UTC 秒/毫秒与 32 字节真随机种子（硬件 TRNG 最佳），主循环周期调用 `tl_client_update_clock(ticks)` 防止 32 位毫秒计数器回绕。
3. **非易失存储回调 `tl_journal_storage`**（`jagonzn-device-sdk/at32/src/jagonzn_lock_journal.h`）：
   - 实现 `read / erase / write`（1KB 页接口，或封装到新芯片的 NVS / SPI Flash / LittleFS）。
4. **锁控串口与门磁**：
   - 实现 `tl_port_lock_read / tl_port_lock_write / tl_port_door_level`，每收到串口字节喂给 `tl_lock_uart_frame_byte` → `tl_lock_runtime_frame`。

### 6.3 原板编译依赖与环境前置（重要：裸拷 `at32/` 无法直接编译）

如在 **JG-M01（AT32F415CBT7）** 原板上重新构建固件，必须准备以下 4 项外部依赖（见 `jagonzn-device-sdk/at32/dependencies.lock.json` 与 `jagonzn-device-sdk/at32/tools/build_test_candidate.py`）：

| 依赖项 | 锁定版本 / 要求 | 获取方式 |
| --- | --- | --- |
| **BearSSL** | Git `https://www.bearssl.org/git/BearSSL` commit `7bea48e5e850ab4cafbe68d3765cdaba13a86d6f`（MIT） | 单独克隆签出，构建脚本通过 `--bearssl` 传入（关闭自动随机源与系统时间） |
| **AT32F415 芯片库 & CH395 驱动** | `ArteryTek.AT32F415_DFP 2.1.8` + 厂商 `at32f4xx.h` / `CH395INC.H` / `CH395CMD.H/.C` | 通过 `--reference-project` 指向原厂工程目录 |
| **编译器工具链** | Keil MDK + **ARMCC 5.06 update 6 build 750**（`--c99 -Ospace --split_sections --library_type=microlib`） | 如切换 GCC/AC6，需改写 `HardFault_Handler` 内联汇编及 scatter 链接脚本 |
| **压缩库 puff** | zlib v1.3.1 流式改写版（8KB 窗口） | **已内置**在 `jagonzn-device-sdk/at32/third_party/puff/`，无需另下 |

### 6.4 AT32F415CBT7（128KB Flash / 32KB SRAM）容量红线与 Layout 4 分区

原板硬件资源极度紧张，截至 2026-11-12 全功能候选编译占用为：
- **应用 Flash**：`85,868 / 86,016 B`（**仅剩余 148 字节**）；
- **静态 SRAM**：`32,752 / 32,768 B`（含 8KB 栈，**仅剩余 16 字节**；实测命令执行后栈写入下界 `5,880 B`）。

**AT32F415 Layout 4（128KB）Flash 布局参考**：

| 地址范围 | 大小 | 用途 |
| --- | --- | --- |
| `0x08000000 .. 0x08001FFF` | 8 KB | Bootloader + 固定共享校验 ABI |
| `0x08002000 .. 0x08016FFF` | 84 KB | 应用程序区（最大 `86,016 B`） |
| `0x08017000 .. 0x080177FF` | 2 KB | 加密长效配置双页 |
| `0x08017800 .. 0x080197FF` | 8 KB | 早期来源双页、随机种子/单调计数区、sLib 保护材料页 |
| `0x08019800 .. 0x0801A7FF` | 4 KB | 业务队列归档双页 + 告警溢出双页（页 4..7） |
| `0x0801A800 .. 0x0801EFFF` | 18 KB | 保留区 |
| `0x0801F000 .. 0x0801FFFF` | 4 KB | 主业务上行队列双页（页 0..1） + 命令去重日志双页（页 2..3） |

> **硬件烧录安全警示**：
> 1. 若测试板已启用 **低级 FAP + sLib** 读保护，解除保护会触发主 Flash 整片擦除；**禁止在 FAP 开启时直接连接 AT32 专用 J-Link 加载器**（其 `InitTarget()` 会隐式执行解锁并擦除全片）。
> 2. 强烈建议量产新板优先评估 **256KB+ Flash / 64KB+ SRAM** 型号（或独立网络模组），避免在 148B 余量下继续叠加业务。

---

## 7. 当前实机验证边界与遗留待核项

交接时请清楚区分**已通过**与**未闭合**项，避免重复踩坑：

- **已实机验证闭环**：
  - sLib + FAP 保护下断电自主冷启动、TLS 1.2 + MQTT 3.1.1 鉴权上线、周期与变更属性入库；
  - 离线历史记录经主/归档队列保原 `messageId` 补报与隔离证据持久化回收；
  - 5 项只读/参数/授时指令（`readDoorState`、`readFirmwareVersion`、`readRelockDelay`、`setRelockDelay`、`setLockTime`）以及 `TL_DOOR_CONFIRMATION` 门磁确认模式下的 `openLock` / `closeLock` 实机 `SUCCEEDED`；
  - 物理拆壳触发 `Path 8 / Sta 1` 防拆事件与 UART 分类诊断计数上报。
- **尚未闭合 / 待与锁控板厂商对齐**：
  - 声光与用户管理 8 条命令（C06～C12、C15）锁控板缺少专用完成回执或用户表回读，目前保守报 `EXECUTION_RESULT_UNKNOWN`；其中 `registerPasswordUser` 测试槽位 201 未在锁控板生效，需核对锁控板 `0x11` 协议约束；
  - 主动 `closeLock` 在无门磁动作时不触发机械动作；
  - 电池电量/ADC 采集（无硬件接线标定）、蓝牙 `Path 5` 独立开锁事件、独立双槽平台自动 OTA、全场景栈峰值与长稳均未验收。

---

## 8. 嵌入式工程师开发与联调 Checklist

1. **宿主机先跑通 C 单元测试（无需硬件）**：
   - 使用 `jagonzn-device-sdk/at32/tools/test_host.py`（GCC `-std=c99 -Wall -Wextra -Werror`）验证协议组包、TLS 交互、命令去重、AES-GCM 密文解封、Flash 双页掉电恢复全部用例通过。
2. **向平台软件负责人领取联调四元组**：
   - `brokerHost` / `brokerPort` / CA 证书；
   - `projectKey` / `deviceKey` / `accessToken`（或模式 B 完整 `projectSecret`）；
   - 已发布的 `modelVersion`（与固件内 `tl_client_set_model_version(...)` 一致）。
3. **最小联调通关顺序（按顺序逐项确认）**：
   - [ ] TLS 1.2 握手通过（证书链 + 有效时间 + SNI 均校验成功）；
   - [ ] MQTT CONNECT 返回 `0x00`，SUBSCRIBE `tc/v1/{projectKey}/{deviceKey}/down/#` 返回 `SUBACK 0x01`；
   - [ ] 收到首条 `up/property/report`（`{"online":true}`）且平台侧显示设备在线；
   - [ ] 门磁开/合触发 `doorOpen` 属性更新与 `up/event/doorChanged` 事件入库；
   - [ ] 接收并正确回复 `readDoorState`、`readFirmwareVersion`、`readRelockDelay`、`setLockTime`；
   - [ ] 拔网线断链期间触发一次本地开锁/门磁变化，插回网线后验证按原 `messageId` 补报并收到 `down/uplink/receipt` 后再删本地缓存；
   - [ ] 同一 `commandId` 重投验证仅回放原结果、不二次动作。
