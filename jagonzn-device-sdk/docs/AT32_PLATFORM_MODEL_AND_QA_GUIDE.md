---
aliases:
  - AT32 智能锁平台侧建模与测试联调指南
tags:
  - device-sdk
  - smart-lock
  - qa
  - handoff
audience: qa-and-platform-engineer
status: active
last_updated: 2026-12-01
---

# 安智云（jagonzn-service）平台侧设备建模、凭据配置与联调测试指南（AT32 / JG-M01 用例）

> **适用对象**：测试工程师、平台软件负责人。
> **阅读分工**：本文专门说明如何在 **安智云（`jagonzn-service`）平台侧** 创建设备类型、导入物模型、发布不可变版本、签发设备接入凭据、配置告警规则，并执行端到端联调验收。**请勿将本文直接当作嵌入式 SDK 开发手册发给嵌入式工程师**；面向嵌入式开发工程师的设备端协议与代码复用文档见 [AT32 智能锁嵌入式 MQTT SDK 开发与接入指南](AT32_EMBEDDED_MQTT_SDK_GUIDE.md)，脱离仓库单发时可直接查阅内联全量 JSON 模板与 15 命令收发样例的 [AT32 SDK 详细参考附录](AT32_EMBEDDED_SDK_REFERENCE_APPENDIX.md)。

---

## 1. 平台侧建模与设备准备流程（5 步闭环）

以下操作既可在安智云控制台（`jagonzn-console`）界面完成，也可通过 `jagonzn-service` 管理 REST API 执行（需项目 `OWNER` 或 `ADMIN` 权限）。

### 第 1 步：创建设备类型（DeviceType）
- **API 入口**：`POST /api/v1/projects/{projectId}/device-types`
- **配置要点**：
  - 接入模式：直连设备（MQTT）；
  - 名称示例：`JG-M01 网口智能锁`；
  - 记录返回的 `deviceTypeId`。

### 第 2 步：录入 / 导入物模型定义（属性、事件、命令）
仓库已提供可直接复用的 JG-M01 完整物模型 JSON 文件：

| 模板文件 | 内容范围 | 适用场景 |
| --- | --- | --- |
| `jagonzn-device-sdk/at32/models/jg_m01_tamper_notice.json` | 完整 **7 属性 + 5 事件**（含 `tamperNotice`） | **正式联调推荐** |
| `jagonzn-device-sdk/at32/models/jg_m01_full_commands.json` | 完整 **15 命令（C01～C15）** | **正式联调推荐** |
| `jagonzn-device-sdk/at32/models/jg_m01_uplink.json` | 早期 6 属性 + 4 事件（不含防拆） | 仅兼容旧 1.0.0 版本回归 |
| `jagonzn-device-sdk/at32/models/jg_m01_diagnostic.json` | 仅 `readDoorState` 1 项只读诊断命令 | 最小只读冒烟测试 |
| `jagonzn-device-sdk/at32/models/jg_m01_manual_commands.json` | C01 可用 + 其余 14 项空入参拒测占位 | 仅用于“未适配指令返回 `UNSUPPORTED_COMMAND`”反例测试 |

- **对应 API 端点**：
  - 属性定义：`/api/v1/projects/{projectId}/device-types/{deviceTypeId}/properties`
  - 事件定义：`/api/v1/projects/{projectId}/device-types/{deviceTypeId}/events`
  - 命令定义：`/api/v1/projects/{projectId}/device-types/{deviceTypeId}/commands`
- **建模检查要点**：
  1. 全部 7 个属性均为只读 `REPORT`（不可下行设置）；
  2. `abnormalOpenNotice`、`passwordTrialNotice`、`tamperNotice` 范围为 `0..1`、`decimalPlaces = 0`，语义为**单次发生信号**；
  3. 平台事件参数不支持 `minimum/maximum` 约束，且平台当前 Schema 子集不执行 `registerPasswordUser/registerCardUser` 的正则 `pattern`，这两类约束由设备固件侧强制校验。

### 第 3 步：发布不可变物模型版本
- **API 入口**：`POST /api/v1/projects/{projectId}/device-types/{typeId}/thing-model-versions`（或 `POST /api/v1/projects/{projectId}/device-types/{id}/publish`）
- **规则**：
  - 版本号须为无前导零语义版本 `major.minor.patch`（如首版 `1.0.0`，含防拆新版 `1.1.0`）；
  - 发布后快照**不可变**；若修改了属性/事件/命令定义，必须递增版本号重新发布并升级设备绑定（`POST /api/v1/projects/{projectId}/devices/{deviceId}/thing-model-binding/upgrades`）。

### 第 4 步：创建测试设备并签发接入凭据
- **方式一：平台预创建（一机一密，联调推荐）**
  - **API 入口**：`POST /api/v1/projects/{projectId}/devices`
  - 创建时选择上述 `deviceTypeId` 并绑定已发布的 `modelVersion`；
  - 记录返回的公开路由 `projectKey`、`deviceKey` 与一次性 64 位小写十六进制密钥 `accessToken`（**仅展示一次，服务端只存哈希，切勿提交到 Git 或写入明文工单**）。
- **方式二：动态注册（一型一密，产线测试）**
  - **API 入口**：`POST /api/v1/emqx/register`（提交 `projectKey`、`productKey`、`productSecret`、`deviceKey`），首次注册换取一次性 `accessToken`。

### 第 5 步：配置告警规则（手动启用）
- **API 入口**：`POST /api/v1/projects/{projectId}/alarm-rules`
- **参考模板**：
  - 离线告警：`jagonzn-device-sdk/at32/models/jg_m01_connection_alarm.template.json`（`propertyKey = "platformConnectionOnline"`, `EQ 0` 触发, `EQ 1` 自动恢复, `MAJOR`）；
  - 防拆告警：`jagonzn-device-sdk/at32/models/jg_m01_tamper_alarm.template.json`（`propertyKey = "tamperNotice"`, `EQ 1` 触发, `LT 0` 禁用自动恢复, `WARNING`）；
  - 异常开门 / 密码试错告警：同防拆规则结构，分别绑定 `abnormalOpenNotice == 1` 与 `passwordTrialNotice == 1`，清除条件设为 `LT 0`（**强制由业务/运维人员人工确认 `ACK` 与清除 `CLEAR`**，避免因设备不发 `0` 导致告警状态误判）。

---

## 2. 交付给嵌入式工程师的联调参数交接清单

平台软件负责人完成第 1 节建模后，通过安全渠道向嵌入式工程师提供以下参数（本表仅作字段清单，不填写真实密钥）：

| 参数项 | 示例 / 格式要求 | 用途说明 |
| --- | --- | --- |
| `brokerHost` & `brokerPort` | 如 `mqtt.example.com` / `8883`（或测试台架 `18883`） | MQTT over TLS 1.2+ 接入地址 |
| CA 根证书 / P-256 信任锚 | PEM 证书或 DN + 65B 未压缩公钥点 | 设备端校验 Broker 证书链与主机名 |
| `projectKey` | `[A-Za-z0-9][A-Za-z0-9_-]{0,63}` | 公开路由前缀与模式 A 用户名第一段 |
| `deviceKey` | `[A-Za-z0-9][A-Za-z0-9_-]{0,63}` | 公开路由设备键与模式 A 用户名第二段 |
| `accessToken` | 64 位小写十六进制 `[0-9a-f]{64}` | 设备密码（模式 A）或用户名（模式 B） |
| `projectSecret`（仅模式 B 需要） | 控制台“连接参数”导出的完整项目密钥 | 仅当固件采用双秘密认证模式时提供 |
| `modelVersion` | 如 `1.1.0` | 与设备当前绑定的已发布版本严格一致 |

---

## 3. 测试工程师端到端联调验收矩阵

### T01：MQTT 连接、TLS 校验与 ACL 安全边界

| 用例编号 | 操作步骤 | 预期结果 |
| --- | --- | --- |
| T01-1 | 使用合法凭据 + TLS 1.2 连接 Broker，订阅 `tc/v1/{projectKey}/{deviceKey}/down/#` 并发送首条 `online:true` | EMQX 认证放行，Console 设备状态变为 `ONLINE`，`lastOnlineAt` 更新 |
| T01-2 | 篡改 `accessToken` 任意 1 位，或使用非法 `clientId` 重连 | EMQX 返回认证拒绝，无法上线 |
| T01-3 | 使用已上线连接尝试向 `.../down/...` 发布，或向其他 `deviceKey` 的 `.../up/...` 发布 | EMQX ACL 直接拒绝，平台不产生任何脏数据 |
| T01-4 | （如测模式 B）使用 `Username = accessToken`、`Password = projectSecret` 连接并在公开 Topic `tc/v1/{projectKey}/{deviceKey}/up/property/report` 发布 | 认证与 ACL 均放行，入库归属与模式 A 完全一致 |

### T02：属性快照与历史曲线核对
- **检查界面 / 接口**：Console 设备详情“属性”页签，或 `GET /api/v1/projects/{projectId}/devices/{deviceId}/telemetry/property/history/versioned`。
- **验收标准**：
  1. 周期上报后影子与历史点包含 `online=true`、`doorOpen`、`unlockCount`、`bleConnected`；
  2. 手动分离/贴合门磁，观察 `doorOpen` 在约 1s 消抖后准确切换为 `true` / `false`；
  3. 确认属性上报 `occurredAt` 超前服务端时间 > 5 分钟的测试报文会被平台拒收（不入库）。

### T03：独立业务事件历史与幂等重放核对
- **检查界面 / 接口**：Console 设备详情“事件历史”页签，或 `GET /api/v1/projects/{projectId}/devices/{deviceId}/events`。
- **验收标准**：
  1. 门磁开/合生成 `doorChanged`（`INFO`）；
  2. 本地密码/远程/动态密码/MF 卡开锁生成 `unlockRecord`（`INFO`，核对 `method`、`passwordIndex`、`cardUid`）；
  3. 门磁打开状态下触发异常开门生成 `abnormalOpen`（`WARNING`）；连续输错 5 次密码生成 `passwordTrialLimit`（`WARNING`）；按压/释放防拆微动开关生成 `tamperNotice`（`WARNING`，`rawPath=8, rawState=1`）；
  4. **幂等与冲突反例**：用相同 `messageId` 原样重发事件，事件总数不增加、不重复计费；用相同 `messageId` 但篡改任意参数重发，平台返回重放冲突（30059）并拒绝写入。

### T04：告警中心全生命周期验收
- **验收标准**：
  1. 拔掉网线超过心跳/离线判定窗口，触发 `DeviceOffline`（`MAJOR`）；插回网线上线后自动恢复；
  2. 触发防拆/异常开门/密码试错 5 次，确认告警中心产生对应活动告警实例；
  3. 测试人员在 Console 执行 **确认（ACK）** 与 **清除（CLEAR）**，核对告警状态正交变更；再次触发同一异常，应能正常产生新的告警实例。

### T05：下行指令派发与终态核对
- **派发接口**：`POST /api/v1/projects/{projectId}/devices/{deviceId}/commands`（须携带 `Idempotency-Key`）
- **结果查询**：`GET /api/v1/projects/{projectId}/devices/{deviceId}/commands/{commandId}/reply`

| 测试组 | 指令与入参 | 测试前置与预期结果 |
| --- | --- | --- |
| **只读与参数组** | `readDoorState` `{}`、`readFirmwareVersion` `{}`、`readRelockDelay` `{}`、`setRelockDelay` `{"seconds":6}`（测完恢复 `5`）、`setLockTime` `{}` | 均应返回 `SUCCEEDED`；核对 `seconds` 读回与手动开锁实际自动回锁时长一致 |
| **开关锁组（门磁确认模式）** | `openLock` `{}`、`closeLock` `{}` | **严格按时序操作**：<br>• `openLock`：先保持门磁贴合（关门）→ 下发指令 → 看到锁舌动作后 **9 秒内** 分离门磁 → 预期 `SUCCEEDED` 并返回 `unlockCount` + 新增 `doorChanged`；若下发前门已开，预期拒绝 `FAILED / STATE_UNAVAILABLE`；<br>• `closeLock`：先保持门磁分离（开门）→ 下发指令 → **9 秒内** 贴合门磁 → 预期 `SUCCEEDED` |
| **加密用户组** | `registerPasswordUser`、`registerCardUser` | **严禁填写明文密码或卡号！** 须先用工具 `jagonzn-device-sdk/at32/tools/sealed_user.py` 传入设备 `projectKey/deviceKey/accessToken` 与 22B 用户计划生成 `{"requestId":"...","sealed":"..."}`，在 **15 秒内** 派发。<br>*边界提示*：当前 JG-M01 锁控板无用户表回读和专用完成回执，预期终态为 `FAILED / EXECUTION_RESULT_UNKNOWN`，不得将此判定为误报 |
| **声光/删用户/出厂组** | `cancelLockAlarm`、`setBuzzer`、`playVoice`、`removePasswordUser`、`removeCardUser`、`restoreFactory` | 受锁控板缺少专用完成回执限制，当前预期为 `FAILED / EXECUTION_RESULT_UNKNOWN`；`restoreFactory` 具有破坏性，**无专项授权禁止执行** |
| **反例与幂等组** | 传入多余字段、越界整数、空 `sealed`、复用过期 `requestId`、同一 `Idempotency-Key` 重试 | 非法入参应返回 `FAILED / INVALID_INPUT` 或 `INVALID_SEALED_INPUT`；重复 `Idempotency-Key` 不重复派发；同 `commandId` 重投设备不重复开锁 |

### T06：离线补报、未校时隔离与受认证运行日志
1. **断网补报**：拔掉网线 → 本地密码开锁或拨动门磁 → 插回网线恢复上线 → 核对平台上出现断网期间的原始 `occurredAt` 与 `sourceRecordId`，无漏报、无重复。
2. **未校时隔离证据**（`GET /api/v1/projects/{projectId}/devices/{deviceId}/quarantine-sources`）：若锁控板在未校时（如 2023 年默认时间）状态下产生记录，核对原件进入隔离证据表（`time_quality = UNVERIFIED`），**不得被篡改时间冒充今日实时事件或触发今日告警**。
3. **设备运行日志**（Console“运行日志”页签或 `GET /api/v1/projects/{projectId}/devices/{deviceId}/runtime-logs`，需 `OWNER/ADMIN` 权限）：核对可见设备低频诊断日志（如 Flash 队列计数、UART 统计、栈水位），且日志正文**绝对不含任何 `accessToken`、密码或卡号**。
