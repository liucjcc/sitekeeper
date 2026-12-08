# 资料摘要（materials_digest）

> 来源目录：`D:/sitekeeper/docs/`。本文件只登记资料来源与可引用事实，正文所有内容均来自下列资料，不引入资料外信息。

## 1. 资料清单

| 资料 | 类型 | 版本/日期 | 覆盖内容 |
|---|---|---|---|
| 站房动环监控软件总体设计.docx | docx | v1.0 / 2026-12-09 | 采集、控制、告警与联动、数据结构四大部分的汇总 |
| 数据采集设计.md | md | v0.7 / 2026-12-09 | 数据模型、配置规范、采集引擎、快照、DO/DI 状态采集、AppManager、线程模型 |
| 控制设计.md | md | v0.8 / 2026-12-09 | ControlLoop 执行流程、上电恢复、nc 常闭、外部入口、人工优先窗口、并发自愈 |
| 报警模块设计.md | md | v0.5 / 2026-12-09 | AlarmEvaluator / AlarmService / LinkageController、规则配置、注入接口、验证记录 |
| API接口文档.md | md | 1.3 / 2026-12-08 | HTTP/SSE 全部端点、字段、状态码、幂等语义 |
| MQTT控制指令设计.md | md | 设计基线（已冻结） | 平台下行指令协议、上行回执、可靠性规则（规划，未实现） |
| 结构体清单.md | md | — | 按模块列出的 struct 清单 |
| 4路/8路串口继电器控制器_通讯协议_智能体版.md | md | — | 控制模块（DO/DI）硬件通讯协议参考 |
| 进度.md | md | — | 进度记录（非设计内容，不纳入报告正文） |

## 2. 可引用关键事实

- 定位：SiteKeeper 是站点动环监控网关，配置驱动的 Modbus RTU/TCP 数据采集 + 8DO/8DI 开关控制；技术栈 C++11 + CMake（≥3.10）+ libmodbus（third_party 静态库）+ nlohmann/json + third_party/mathexpr。
- 两条主线：采集（只读轮询、按端口分线程）与控制（独立专用控制口、写线圈 + DI 回馈确认）；互不共用端口/线程/锁，仅通过 AppManager 接线。
- 数据模型链条：port → channel → block → register ──bits 展开──▶ tag → PointValue。
- 采集点表与快照：采集帧长度 = 采集点表点数；快照长度 = 总点数（采集点 + 计算点）。
- 采集节拍：绝对节拍，落后不追赶；块级失败退避 2s/5s/15s/60s；整轮全失败 3 次 → close + 5s/30s 退避重开。
- 控制执行：写线圈 05 → 写成功即开人工优先窗口并落盘 → 回读校验（3×20ms 短重试）→ DI 确认（confirm_poll_interval_ms，默认 150；confirm_timeout_ms 默认 5000）。
- 物理/逻辑换算：物理线圈值 = 逻辑值 XOR nc，仅在 ControlLoop 执行；对外一律逻辑语义。
- 告警：500ms 扫描；根级 alarm 规则（code/name/label/enable/delay/tag/condition/linkage）；delay 默认 5 秒（0~600）；坏点冻结；变化才回调。
- 联动：纠偏线程 500ms 一轮；失败退避 2s/5s/15s/60s；同 DO 反向 target 加载期拒绝。
- API：默认端口 9100；token 可选；SSE `stream_interval_ms` 默认 1000（最小 200）、`max_clients` 默认 2；控制回执缓存 64 条、TTL 10 分钟。
- MQTT（规划）：主题 `{root}/{owner}/{catalog}/{deviceId}/down` 与 `up/ack`、`up/response`、`up/data`；QoS1；root 默认 `qdrgdz`；设备侧执行超时默认 5s < 平台指令超时 60s < UI 等待 120s。
- 构建：Ninja + VS2019，构建目录 `out/build/x64-Debug`，产物 `out/Debug/`；模拟器 `modbus_sim.exe` 监听 127.0.0.1:1502 / 1503。
- 验证记录：2026-12-09 告警与控制侧改动构建通过，ctest 26 项全部通过。
