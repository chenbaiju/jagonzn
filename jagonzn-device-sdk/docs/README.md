---
aliases:
  - 安智云（Jagonzn）设备 SDK 文档索引
tags:
  - device-sdk
  - smart-lock
  - at32
  - jt808
status: active
last_updated: 2026-12-01
---

# 安智云（Jagonzn）设备 SDK 文档索引（AT32 / JT808）

> **目录说明**：本目录维护安智云（`jagonzn-service`）设备端 SDK（`at32/`、`jt808/`）及配套嵌入式接入、平台建模与测试联调文档。AT32 源码及头文件前缀统一为 `jagonzn_*.{h,c}`，全部 77 个 `.h/.c` 文件均已补齐规范中文注释。

## 文档导航

| 文档 | 适用对象 | 说明 |
| --- | --- | --- |
| [AT32 智能锁嵌入式 MQTT SDK 开发与接入指南](AT32_EMBEDDED_MQTT_SDK_GUIDE.md) | **嵌入式开发工程师（主交付）** | 设备端 MQTT 3.1.1 + TLS 1.2+ 接入规范、6 条通信铁律、上下行报文协议、7 属性/5 事件/15 命令与 `55 AA` 串口映射、源码分层复用与移植、128KB 容量红线与联调 Checklist |
| [AT32 智能锁 Windows 编译与烧录完整指南](AT32_WINDOWS_FLASHING_GUIDE.md) | **嵌入式 / 测试 / 产线工程师** | Windows 下 ARMCC 5.06 + J-Link 完整编译烧录 SOP（无保护板 Layout 3、保护板 Layout 4 自主启动、Keil/J-Flash 日常调试与避坑速查） |
| [AT32 智能锁 SDK 详细参考附录](AT32_EMBEDDED_SDK_REFERENCE_APPENDIX.md) | **嵌入式 + 测试共用参考** | 77 个源码文件逐文件职责总表、5 个事件 + 15 个命令完整收发 JSON 报文样例、独立外发自包含 JSON 模板全文 |
| [AT32 智能锁平台侧建模与测试联调指南](AT32_PLATFORM_MODEL_AND_QA_GUIDE.md) | **测试工程师 / 平台侧** | 平台侧 5 步建模与凭据签发流程、联调四元组交接清单、T01～T06 端到端 QA 验收矩阵 |
| [AT32 原板工具与实验固件说明](../at32/README.md) | 嵌入式 / 维护人员 | 构建工具链（ARMCC 5.06u6 b750 / BearSSL / DFP 2.1.8）、Layout 2/3/4 布局与 PC 辅助工具使用说明 |
| [JG-M01 网口智能锁适配与验收记录](JG_M01.md) | 历史追溯 | 原厂工程盘点、历史候选演进与早期实物回执 |
| [JG-M01 上下行差异与开发测试计划](JG_M01_CAPABILITY_GAPS_AND_PLAN.md) | 开发 / 验收跟踪 | R01～R06 能力差异、实板保护安装、门磁确认实测及遗留硬件/协议边界 |
| [JT808 协议与锁具对接参考](../jt808/jt808.md) | 嵌入式 / 后端参考 | JT808 协议报文定义、开关锁门磁确认流程与配图资料 |
