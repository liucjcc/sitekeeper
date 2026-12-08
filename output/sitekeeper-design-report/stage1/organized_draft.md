# SiteKeeper 软件设计报告

## 1 概述

### 1.1 项目定位

SiteKeeper 是站点动环监控网关：配置驱动的 Modbus RTU/TCP 数据采集 + 8DO/8DI 开关控制。系统有两条主线：

- 采集：只读轮询，按端口分线程，把寄存器原始值解码成工程值写入快照。
- 控制：独立专用控制口，写线圈 + DI 回馈确认，所有设备控制只走这条链路。

采集与控制互不共用端口、互不共享线程，只通过 AppManager 接线。告警模块（`src/alarm`）以拉模型读快照，联动经注入的 executor 走控制链路；console（`src/console`）与 HTTP API（`src/api`）提供对外入口。这些模块不改变上述两条主线。

### 1.2 技术栈与运行环境

| 项 | 内容 |
|---|---|
| 语言标准 | C++11 |
| 构建 | CMake ≥ 3.10，Ninja 生成器，MSVC 需 `/utf-8` |
| 通信 | 内置 libmodbus（`third_party/libmodbus`，按静态库编译） |
| JSON | nlohmann/json |
| 公式 | `third_party/mathexpr` |
| 入口 | `src/sitekeeper.cpp` |
| 产物 | `out/Debug/`（构建目录 `out/build/x64-Debug`） |
| 本地调试 | `tools/modbus_sim.cpp`（Modbus TCP 从站模拟器） |

### 1.3 报告范围与依据

本报告依据 `docs/` 下各功能模块设计报告整理，覆盖数据采集、设备控制、告警与联动、对外接口、数据结构、构建与验证六大部分。字段与行为细节以《数据采集设计》《控制设计》《报警模块设计》《API 接口文档》《MQTT 控制指令设计》《结构体清单》及源码为准。

各模块文档的版本状态如下。

| 模块文档 | 版本 | 日期 | 状态 |
|---|---|---|---|
| 数据采集设计 | v0.7 | 2026-12-09 | 与当前代码同步 |
| 控制设计 | v0.8 | 2026-12-09 | 与当前代码同步 |
| 报警模块设计 | v0.5 | 2026-12-09 | 与代码同步 |
| API 接口文档 | 1.3 | 2026-12-08 | 描述实际实现接口 |
| MQTT 控制指令设计 | 设计基线 | — | 已冻结，尚未实现 |
| 站房动环监控软件总体设计 | v1.0 | 2026-12-09 | 与当前代码同步 |

### 1.4 核心设计原则

- 配置驱动：端口、通道、块、寄存器、位定义、告警规则、控制通道全部由 JSON 配置描述，启动期校验失败即拒绝运行。
- 采集与控制隔离：不同端口、不同线程、不同锁，互不阻塞。
- 物理与逻辑分离：对外接口一律使用设备逻辑态 on/off，物理线圈值 = 逻辑值 XOR `nc`，换算只在 ControlLoop 执行。
- 模块间只经注入通信：告警模块不 include `bus/`、`control/` 任何头文件，控制能力全部经 `std::function` 注入。
- 组装根不放业务逻辑：AppManager 只做创建、接线、生命周期与调试打印。
- 设计文档以源码为准：代码变更时同步更新文档。

## 2 总体架构

### 2.1 系统分层与数据流

系统自下而上分为配置层、采集层、快照层、告警层、控制层与对外接口层。

| 层次 | 组件 | 职责 |
|---|---|---|
| 配置层 | `ModbusConfig` / `AppConfig` | JSON 解析、校验、通道 id 自动分配 |
| 编译层 | `TagCompiler` → `CompiledTags` | 点表编译、by_channel 索引、点位全名映射 |
| 采集层 | `ModbusClient` → `Decode` / `Formula` → `AcquisitionEngine` | 帧层通信、寄存器解码、公式变换、按端口轮询 |
| 快照层 | `SnapshotStore` | 全局最新值表，多端口部分帧合并 |
| 告警层 | `AlarmService` / `AlarmEvaluator` / `LinkageController` | 规则判定、事件输出、现场联动 |
| 控制层 | `ControlLoop` | 写线圈、回读校验、DI 确认、上电恢复、DI 常态轮询 |
| 接口层 | `ConsoleServer` / `ApiServer` | TCP 行命令控制台、HTTP/SSE 服务 |
| 组装层 | `AppManager` | 对象创建、回调注入、生命周期管理 |

关键数据流：配置 → 点表 → 采集帧 → 快照 → 报警评估 → 联动状态 → 控制命令，单向流动；反向只有 DO 状态读取（用于“已到位不重发”）。

后续模块（MQTT 通讯、离线缓存）仍由 AppManager 创建并以回调注入接线，例如 `comm.set_command_handler(...)` → 内部队列 → 控制 worker，`control.set_result_handler(...)` → comm 回执。

### 2.2 目录与模块职责

| 目录 | 职责 |
|---|---|
| `src/common/` | 全系统共享的最小类型（`Quality`），不允许依赖任何业务模块 |
| `src/tag/` | 静态配置定义与解析（`ModbusConfig`）、配置校验、点表编译（`TagCompiler`/`TagDef`） |
| `src/bus/` | 数据采集总线：Modbus 帧层客户端、寄存器解码、公式变换、采集引擎 |
| `src/snap/` | 运行值结构（`PointValue`/`AcquisitionFrame`）、最新值快照（`SnapshotStore`）、离线缓存壳（`OfflineCache`） |
| `src/control/` | 控制配置/类型、`ControlLoop`（写线圈 + DI 确认 + DI 轮询） |
| `src/alarm/` | 告警判定、模块服务门面与现场联动 |
| `src/console/` | 内置 TCP 控制台（`get snap` / `ctl`，默认端口 9000） |
| `src/api/` | HTTP/SSE 对外接口（默认端口 9100） |
| `src/sys/` | 系统资源监控（CPU/内存/磁盘/负载/运行时长） |
| `src/app/` | `AppManager` 顶层组装、`AppConfig` 对外配置 |
| `tools/` | `modbus_sim` 本地模拟器 |

### 2.3 线程模型

| 线程 | 归属 | 节拍 | 共享数据 | 同步 |
|---|---|---|---|---|
| 主线程 | main（demo） | 1s 打印 | SnapshotStore 读 | snap 锁 |
| 采集线程 × N | AcquisitionEngine | `poll_interval_ms` | 自己的 frame；回调写 snap | snap 锁 |
| 控制线程 × 1 | AppManager | `di_poll_interval_ms` | ControlLoop 缓存 | control 锁 |
| 告警扫描线程 × 1 | AlarmService | 500ms | SnapshotStore 读、告警状态 | evaluator 锁 |
| 联动纠偏线程 × 1 | LinkageController | 500ms | 规则状态、DO 状态 | 规则锁；executor 可能阻塞至确认超时 |
| console 服务线程 × 1 | ConsoleServer | 事件驱动 | 快照/点表只读 | 无自有锁；`ctl` 阻塞只影响该客户端 |

- 帧回调在采集线程内同步执行（`snap_.apply` 加锁），不等待其他模块。
- 控制与采集互不阻塞：不同端口、不同线程、不同锁。
- 停止全部使用条件变量 + 停止标志，join 收尾。

### 2.4 AppManager 组装与生命周期

职责边界：只做创建、接线、生命周期和调试打印，不放业务逻辑。

`start(config_path)` 流程：

1. `ModbusConfig::load_config`（解析 + 校验，通道 id 自动分配）。
2. `compile_tags` → `CompiledTags`，打印配置概要与编译点表（按通道分组）。
3. 逐启用端口创建 `AcquisitionEngine`，回调注入 `snap_.apply(frame)`；端口启动失败打印后跳过；没有任何引擎可用则启动失败。
4. 配置有 control 节：`ControlLoop::start` + 启动 DI 轮询线程；控制启动失败仅打印，不阻止整体启动。
5. `AlarmService::start`（致命：失败则整体启动失败）；控制回路可用时注入 executor/read_do，否则联动跳过、告警照常。
6. `app_config.json` 有 console / api 节：`ConsoleServer::start` / `ApiServer::start`（注入快照 / 点表 / control 执行器）；失败仅打印。

`stop()` 顺序：`console_.stop()` → `alarm_.stop()` → 控制线程停止并 join → `ControlLoop::stop()` → 各采集引擎 stop + 清空。告警必须先于控制回路停止，因为联动线程内会调用 executor。

对外访问器：`snapshot()` / `compiled()` / `control()`；调试打印：`print_compiled_tags()`（启动时）、`print_snapshot()`（采集快照）、`print_control()`（位图 + DI/DO 明细，与快照打印彻底分离）。

## 3 数据采集设计

### 3.1 数据模型

层级链条：`port → channel → block → register ──bits 展开──▶ tag → PointValue`。

| 层级 | 含义 |
|---|---|
| port | 一个串口/TCP 通道（RS485 总线），有轮询周期；端口级无 `slave_id` |
| channel | 配置分组单位，一台设备一个 channel；`slave_id` 必填、无端口继承。channel ≠ 物理设备：同一物理设备可拆成两个 channel 共用同一 `slave_id` |
| block | 一段连续寄存器窗口，引擎对每个 block 做一次批量读（功能码 03） |
| register | 寄存器配置（类型/字节序/小数位/变换/位定义），纯采集定义、不含告警配置 |
| tag | 运行期点位；一个 register 至少展开出一个 tag，配了 `bits` 则每个位一个 tag |
| PointValue | tag 的运行值，下标 = `tag.id` |

关系规则：

- 每个 registerconfig 至少解析出一个 `TagDef`：无 `bits` → 1 个（`bit_index=-1`）；有 N 个 `bits` → N 个。
- 每个 tag 对应唯一的 registerconfig（持有指针）；一个 registerconfig 可对应多个 tag（多对一）。
- 每个 tag 对应唯一的 PointValue，`tag.id` = 数组下标，编译时连续自增、无空洞。
- 采集帧（`AcquisitionFrame`）长度 = 采集点表点数（`table.tags.size()`），多端口共用同一采集点表、各管各的槽位，这是帧合并的基础；快照长度 = 总点数（采集点 + 计算点），计算点由 `ComputedEvaluator` 每帧追加写入。

主要结构体说明如下。

| 结构体 | 位置 | 关键字段与说明 |
|---|---|---|
| `PortConfig` | tag/ModbusConfig.h | `port_label`、`enable`（false=不校验设备参数/不编译/不启动）、`port_name`、`port_settings`、`poll_interval_ms`（≥50）、`timeout_ms`（0=默认）、`channels`；端口级无 `slave_id`；`states_register` 已解析但当前未使用（遗留） |
| `ChannelConfig` | tag/ModbusConfig.h | `id`（加载时按端口→通道顺序自动分配，1 起）、`name`、`label`、`slave_id`（必填）、`blocks` |
| `BlockConfig` | tag/ModbusConfig.h | `start_addr`、`length`（≤125）、`description`、`registers` |
| `RegisterConfig` | tag/ModbusConfig.h | `offset`、`length`、`name`、`label`、`type`、`byte_order`、`decimals`（float 缺省 5，其他 0）、`unit`、`bits`、`transform` |
| `BitConfig` | tag/ModbusConfig.h | `bit`、`name`（英文标识）、`label`（中文显示名，可空） |
| `TagDef` | tag/TagDef.h | `id`、`const RegisterConfig* reg`、`channel_id`、`reg_addr`（绝对值）、`bit_index`（-1=整寄存器） |
| `TagTable` | tag/TagDef.h | `std::vector<TagDef>`，下标即 tag.id |
| `CompiledTags` | tag/TagCompiler.h | `table` + `by_channel`（通道 id → tag id 列表）+ `name_to_id`（点位全名 → tag id，含计算点） |
| `PointValue` | snap/PointValue.h | `value`（工程值）、`raw`（寄存器原始数值）、`ts_ms`、`quality` |
| `AcquisitionFrame` | snap/PointValue.h | `seq`、`ts_ms`、`points`（尺寸=采集点表点数，不含计算点） |

### 3.2 配置规范（modbus JSON）

modbus 配置文件描述设备侧的全部静态信息：端口与通道、寄存器与位定义、控制通道定义、根级告警规则。对外交互配置（console / api）不在本文件，已拆分到独立的 `app_config.json`。

#### 3.2.1 顶层结构

```json
{
  "version": "1.0",
  "byte_order_presets": {
    "default": "ABCD",
    "INT32": "ABCD",
    "UINT32": "ABCD",
    "FLOAT": "CDAB"
  },
  "ports": [ ... ],
  "control": { ... },
  "alarm": [ ... ]
}
```

| 字段 | 必填 | 说明 |
|---|---|---|
| `version` | 否 | 仅信息字段，当前不做校验 |
| `byte_order_presets` | 否 | 字节序预设 |
| `ports` | 是 | 非空数组 |
| `control` | 否 | 存在则启用控制回路 |
| `alarm` | 否 | 根级告警规则数组（含可选联动） |
| `console` / `api` | — | 不在 modbus 配置：已拆分到独立 `app_config.json`（含 `device_id`，mqtt 预留），旧键忽略 |

#### 3.2.2 寄存器类型与字节序

| type | 占用寄存器数 | 说明 |
|---|---|---|
| `bool` / `int16` / `uint16` | 1 | 16 位，字节序无意义 |
| `int32` / `uint32` / `float` | 2 | 32 位，受 `byte_order` 影响 |

不支持 `string` 类型（`RegValueType` 无对应项）。

`byte_order` 解析优先级：

1. 显式配置：字面量 `none`/`ABCD`/`BADC`/`CDAB`/`DCBA`，或 `byte_order_presets` 中的自定义别名（别名即预设名）。
2. 未配置（或写 `none`）且类型为 32 位：按类型键查预设 `INT32` → `UINT32` → `FLOAT`。
3. 仍没有：查 `default`。
4. 最终兜底：按 ABCD 解码（`ByteOrder32::None` 与 ABCD 解码等价）。

16 位和位点位不参与查找。推荐把预设键写全，各类型独立可调。

#### 3.2.3 register 字段

| 字段 | 说明 |
|---|---|
| `offset` / `length` | 在 block 窗口内的偏移与寄存器宽度 |
| `name` / `label` / `unit` | 英文标识 / 中文显示名（可空） / 单位 |
| `decimals` | 小数位（float 缺省 5，其他类型 0）；暂未参与舍入，随上传实现 |
| `bits` | `[{bit, name, label}]`，把寄存器展开成位点位；`bit` 范围 `0..16*length-1`；float 不支持 |
| `transform` | `none` / `formula`（`expression`，mathexpr 求值；求值失败保留原值，结果非有限置 Bad）/ `bcd`（`bcd_digits`，低半字节递推解码，任一 nibble>9 → Bad；仅整数类型，digits ≤ 4×length） |

#### 3.2.4 启动期校验规则

- `port_label` 非空且不重复；通道 `id` 加载时自动分配，无需配置。
- 启用端口：`port_name` 非空、`poll_interval_ms` ≥ 50（防总线满负荷）、`timeout_ms` 0~60000（0 = libmodbus 默认）；`port_settings` 非空——`"tcp"` 时 `port_name` 须为严格 `host:port`，RTU 时须能被串口参数解析（`9600,8,N,1` 形式，支持 230400/460800）；通道 `slave_id` 须在 0..247（0 打印广播地址警告，>247 加载失败）。
- `block.length` ≤ 125（Modbus 单次读取上限）；`start_addr + length - 1` ≤ 65535（地址 16 位上界，防组帧截断绕回）；寄存器 `offset ≥ 0`、不超出 block 范围。
- 类型宽度匹配（float 必须 2 个寄存器等）；float NaN/Inf 解码时置 Bad；formula 变换结果与计算点结果非有限（NaN/Inf）统一置 Bad、值清零。
- 点位命名（编译期）：寄存器 `name` 非空；同一寄存器 `bit` 号与 `bit` 名（非空时）唯一；全局点位全名（含位点位、公式名）唯一，重复报错。
- 位定义越界、formula 表达式为空、BCD 参数非法（float/bool 不支持、digits 超出 1..4×length）→ 报错。
- control 节：`port_label`/`port_name`/`slave_id` 必填（slave_id=0 警告），DO/DI 定义校验（`confirm.di` 须在 `di_channels` 中定义、`confirm.status` 仅 `on`/`off`）。
- 空结构允许（空 channel/block/register 不报错）；只有全表一个点位都没有时，编译阶段报“配置中没有任何点位”。
- `enable:false` 的端口：只校验 `port_label`，跳过设备参数与点位校验、不编译、不启动。

### 3.3 采集实现

采集链路自下而上由四个组件构成：ModbusClient 负责帧层通信，Decode 负责寄存器解码，Formula 负责公式变换与计算点，AcquisitionEngine 负责按端口轮询并整帧回调。

#### 3.3.1 ModbusClient（帧层）

`bus/ModbusClient.h`，纯帧层、不含策略：

- 连接：`open_rtu`（串口参数 `9600,8,N,1` 形式）/ `open_tcp`（`host:port`）。
- 功能码：03 读保持寄存器、01 读线圈、02 读离散输入、05 写单线圈、0F 写多线圈。
- `set_slave_id` 在通道/命令间切换从站。
- 未显式设置超时，使用 libmodbus 默认响应超时；采集引擎按连续失败自愈：整轮全部失败 3 次后关闭连接，按 5s/30s 退避重开（成功恢复 `Good` 并打印一次恢复日志），失败期间点位按 `Timeout` 上报。

#### 3.3.2 Decode（解码）

- `combine32`：按 ABCD/BADC/CDAB/DCBA 合并两个 16 位字。
- `raw` 始终保存寄存器原始数值，`value = transform(raw)`，便于排查。
- 位点位：`value` = 对应位（0/1），`raw` = 整字（或 32 位合并值），位点位不做 transform。
- float NaN/Inf → `quality=Bad`，值清零，避免污染快照。
- BCD：从 `raw` 低半字节起按 `bcd_digits` 递推十进制；任一 nibble > 9 → value=0、quality=Bad。

#### 3.3.3 Formula（公式与计算点）

- 基于 `third_party/mathexpr` 求值，带编译缓存：同一表达式 + 变量名序列只编译一次，采集时仅代入变量。
- 求值失败返回原值（单参版本），结果非有限由调用方置 Bad（寄存器 transform 与计算点均检查）。
- 公式输入仅限采集点位，禁止公式间级联（编译期拒绝，避免晚一帧与依赖环）；计算点可被报警规则 tag 引用。

#### 3.3.4 AcquisitionEngine（每个启用端口一个）

启动流程（`start`）：

1. `build_plan`：遍历端口配置，跳过“展开后无 tag”的块/通道，生成三层计划——`ChannelPlan{slave_id, blocks}` / `BlockPlan{block*, regs}` / `RegGroup{reg*, word_offset, tag_ids}`；计划为空 → 启动失败（“没有可采集的点位”）。
2. `open_client`：TCP 或 RTU 连接。
3. 帧分配：`frame_.points` 尺寸 = 采集点表点数（只负责自己的槽位，计算点不在采集帧内）。
4. 启动线程 `run()`。

轮询模型（`run`）：

- 节拍：绝对节拍 `next += poll_interval`；若处理慢于节拍，`next = now + poll_interval`（落后不追赶，保证两轮之间至少间隔一个周期，不会连发占满总线）。
- 断线自愈：整轮全部块读失败累计 3 次 → `close()`，5s 后重开；重开失败退避到 30s 上限；成功后清零块级退避并打印一次恢复日志。
- 停止：`stop_requested_` + `condition_variable::wait_until`，`stop()` 立即唤醒并 join。

单轮采集（`poll_once`）：

1. 清帧（全部置默认 Bad）、`seq = ++seq_`。
2. 逐 channel：`set_slave_id`（失败 → 该通道所有 tag 标 `Timeout`）。
3. 逐 block：退避期内（上次读取失败后 2s/5s/15s/60s 递增）跳过不读，该块 tag 标 `Timeout`；否则一次批量读 03（失败 → 计数、进入退避，首次及每 10 次打印失败日志）。
4. 成功块：逐 RegGroup 调 `decode_register` 写入 `points[tag_id]`（并清零该块退避）。
5. 帧尾：给本引擎覆盖的所有点位统一打 `ts_ms`（含 Timeout/Bad，快照据此判断本帧覆盖面）。
6. 回调 `callback_(frame_)` → AppManager 注入的 `snap_.apply(frame)`。

### 3.4 快照（SnapshotStore）

- 全局唯一的最新值表，下标 = `tag.id`。
- `apply(frame)`：加锁合并，只复制 `ts_ms != 0` 的点位；同步更新 `seq_`/`ts_ms_` 为本次 apply 的帧值。
- `all()`：全量拷贝（供上传打包）；`get(id)`：越界返回 Bad 默认值；均加锁。
- 关键不变量：每个端口的帧是部分帧（只给自己覆盖的点打 ts），合并时不会抹掉其他端口的值。
- `seq()`/`ts_ms()` 是“最近一次 apply”的值（最后到达的端口），不是全局周期；点级新鲜度看各点的 `ts_ms`。
- 后续上传方向：从 `snapshot.all()` + `TagTable`（name/unit/decimals）组装 JSON，而不是用单个引擎的帧。

### 3.5 质量码

| Quality | 含义 |
|---|---|
| `Good` | 读取成功、解码有效 |
| `Timeout` | 从站无响应 / 批量读失败（整块降级） |
| `Bad` | 尚未采集 / 解码失败（NaN、BCD 非法、未知类型） |

### 3.6 DO/DI 状态采集与上报

- AppManager 的控制线程按 `di_poll_interval_ms` 调 `poll_di()`，整块读 02（设备侧默认 8 位；`ZQWL-IO-CN1R4` 读 4 位），刷新 DI 缓存；读失败时 DI/DO 缓存质量置 `Timeout`（值保留），控制口按 5s 限频自动重连。
- 单点查询：`di(no)` / `do_state(no)`。
- 位图接口（供平台实时显示开关状态）：`uint16_t di_mask()` / `uint16_t do_mask()`，bit n = 通道 n（`do_mask` 已按 nc 换算为逻辑位图）。
- 快照的 `control` 块由 AppManager 从 ControlLoop 缓存组装：`di_mask`/`do_mask` + `di[]`/`do[]`，每路 `{value, quality, ts}`，已配置通道附带 `name`/`label`。
- DO/DI 状态显示文本（`status {"1","0"}`）经 `GET /api/v1/control` 下发，供 ConfigTool 渲染。

## 4 设备控制设计

### 4.1 定位与原则

- 控制口是写入链路的第一块：先打通写线圈 + 读回馈 + 状态位图，MQTT/协议适配后续再挂。
- 独立专用控制口（`port_label`/`port_name` 单列），不与采集端口、线程、锁混用。
- 外部入口（console `ctl` / HTTP `POST /api/v1/control` / 未来 MQTT）统一走 `ControlLoop::execute(target)`，先写线圈、再读 DI 确认。
- 设备号 0~7；上电恢复策略 `power_on`：`off`（默认）/`on`/`last`。
- 写失败、读失败、确认超时都要有明确 `ControlResult` 语义，不静默。

### 4.2 DO/DI 电平与开关语义

| 信号 | 值 | 含义 |
|---|---|---|
| DO 写 1（on） | 线圈得电 | 继电器吸合 |
| DO 写 0（off） | 线圈失电 | 继电器断开 |
| DI 1（on） | — | 高电平 / 导通 |
| DI 0（off） | — | 低电平 |

- 对外接口一律为设备逻辑态 on/off；物理线圈值 = 逻辑值 XOR `nc`，换算只在 ControlLoop 执行；console `ctl do=N 1/0` 同为逻辑语义，物理原值经 HTTP `GET /api/v1/snap` 的 DO `raw` 查看。
- 配 `nc: true` 后：逻辑“设备开”= 写 0（断开），所有入口（console/HTTP/联动/power_on）语义不变。
- DI 现场反相（如常闭门磁）不改电平定义，用 `confirm.status` 配期望值即可。

### 4.3 运行期类型

| 类型 | 位置 | 说明 |
|---|---|---|
| `ControlConfig` | control/ControlConfig.h | `port_label`/`port_name`/`port_settings`/`slave_id`；`do_start_addr`/`di_start_addr`；`model`；`di_poll_interval_ms`/`confirm_poll_interval_ms`；`manual_override_ms`（默认 600000，0 = 关闭）；`do_channels`/`di_channels` |
| `DOChannelConfig` | control/ControlConfig.h | `do_no`、`name`、`label`、`power_on`（off/on/last）、`nc`、`confirm_di`/`confirm_value`（由 `confirm{di,status}` 解析）、`confirm_timeout_ms` |
| `DIChannelConfig` | control/ControlConfig.h | `di_no`、`name`、`label`、`on_text`/`off_text`（由 `status{"1","0"}` 解析，显示用） |
| `ControlIoValue` | control/ControlTypes.h | `value`/`quality`/`ts_ms`；DO `value` 为物理原值，逻辑态经 `logical_do()` 换算 |
| `ControlRequest` | control/ControlTypes.h | `cmd_id`、`do_no`、`target`（设备逻辑态）、`manual`（true = 人工命令，写成功后开人工优先窗口） |
| `ControlResult` | control/ControlTypes.h | `cmd_id`/`ok`/`actual_di`/`err_code` → console/API 回执 |

4 路型号（`ZQWL-IO-CN1R4`）只有 DO0~3 / DI0~3；不存在的通道缓存 `quality` 恒为 `Bad`（value 0 仅为占位），不会以 Good 上报。

### 4.4 控制通道配置字段

| 字段 | 说明 |
|---|---|
| `port_label` / `port_name` / `port_settings` / `slave_id` | 控制口连接参数 |
| `do_start_addr` / `di_start_addr` | 逻辑通道号 0..7 映射到实际线圈/离散输入起始地址 |
| `model` | 模块型号：留空 = 默认 8 路；`ZQWL-IO-CN1R4` = 4 路（FC02 只读 4 点，DO 仅 0~3） |
| `di_poll_interval_ms` | 平时 DI 轮询周期（默认 1000） |
| `confirm_poll_interval_ms` | 命令确认期间 DI 轮询周期（默认 150） |
| `manual_override_ms` | 人工优先窗口（默认 600000，0 = 关闭） |
| `do_channels[]` | `{do_no, name, label, power_on, nc, status{"1","0"}, confirm{di,status}, confirm_timeout_ms}` |
| `di_channels[]` | `{di_no, name, label, status{"1","0"}}` |

- `power_on`：上电恢复策略 `off`（默认断开，最安全）/ `on`（闭合）/ `last`（恢复断电前状态）。
- `nc`：常闭接线反相，缺省 `false`；`true` 时逻辑“设备开”对应继电器断开，物理线圈值 = 逻辑值 XOR `nc`。
- `confirm`：反馈确认；`di` 为反馈路号（须在 `di_channels` 中定义），`status` 为设备逻辑开时的期望 DI 状态（`on` = 值 1 / `off` = 值 0，nc 通道按设备态填、不反填）；省略 = 无反馈。
- `confirm_timeout_ms`：反馈确认超时窗口（默认 5000）。
- `status`（DO/DI 通道）：状态显示文本，`on` 对应值 1、`off` 对应值 0，可空；`GET /api/v1/control` 回传，ConfigTool 按文本显示，空回退 1/0。

### 4.5 命令执行流程（execute）

```text
execute(target)
  ├─ 1. 加总线锁（阻塞等待，最长 ≤ 一次确认时长）
  ├─ 2. 逻辑 → 物理换算（物理 = target XOR nc），写线圈 05
  │      失败 → 返回"写线圈失败"
  ├─ 3. 写成功即为人工意图已下发：开人工优先窗口（manual=true）
  │      + 刷新 DO 缓存并落盘；回读失败不影响本步
  ├─ 4. 回读 DO 校验（短重试 3 次 × 20ms，抵消继电器状态刷新滞后）
  │      仍不一致 → "回读校验失败"，该路质量置 Timeout
  ├─ 5. 无反馈通道：直接返回 success（毫秒级完成，不做确认）
  ├─ 6. 有反馈通道：
  │     ├─ 确认期间按 confirm_poll_interval_ms 轮询 DI
  │     │   （常态周期 di_poll_interval_ms 暂停，避免两处抢读）
  │     ├─ 读失败 → "DI 读取失败"；超过 confirm_timeout_ms → "执行超时"
  │     ├─ 等待 DI[confirm_di] 达到 confirm_value（开时）/ 其反（关时）
  │     └─ 成功 → ControlResult success
  └─ 7. 释放锁
```

- 回执语义：写失败和确认失败都是 `execute` 的返回值，不做重试。
- 确认期望按逻辑态计算：`confirm.status` = 设备逻辑开时的 DI 期望值。
- 写后回读 + DI 期望构成双条件：回读校验写命令是否生效，DI 校验设备反馈；仅靠 DI 无法区分“设备停”与“反馈线断”。
- console 先回 `OK accepted` 再执行阻塞确认，结果行回 `done` / `timeout` / `failed`。
- HTTP `POST /api/v1/control` 同步等待执行结果后回执（带 `cmd_id` 幂等保护与 `device busy` 忙锁）。
- 已修复：无反馈通道关闭时曾误判 `None→0` 为“反馈已到位”（提前成功）；现改为仅在配置了 `confirm` 的通道才做确认等待。

### 4.6 上电恢复（power_on）

| 策略 | 行为 |
|---|---|
| `off`（默认） | 上电保持设备关，最安全 |
| `on` | 上电开 |
| `last` | 网关自身落盘记忆上次逻辑状态，启动时恢复（4 路模块内部并不持久记忆，靠网关恢复） |

以上均为设备逻辑态，写线圈前按 `nc` 换算。状态文件 `do_state.json` 逐行 `路号=逻辑值`，首行 `v2` 为格式标记；无标记旧文件按物理态自动转换。上电恢复在 ControlLoop 启动阶段执行，恢复本身不走 `execute()` 的确认流程（设备还没运行，确认无意义）。

### 4.7 常闭接线（nc）与断电确认接线规范

现场存在“继电器断开 = 设备开、吸合 = 设备关”（常闭接线）的情况。

- 配置：DO 通道 `nc` 字段（缺省 `false`）。
- 换算：物理线圈值 = 逻辑值 XOR `nc`，只在 ControlLoop 执行；console、HTTP `power`、报警联动 `linkage.target`、`power_on` 恢复全部使用设备逻辑语义。
- 确认期望按逻辑态计算：`confirm.status` = 设备逻辑开时的 DI 期望值；现场常闭设备按设备态填（如运行反馈接常开触点则配 `on`）。
- 迁移：`nc=true` 且旧配置按物理基准反填过 `confirm.status` 的，升级后需改为设备逻辑开时的期望值。
- DI 不设 `nc`：反相需求由 `confirm.status` 表达。
- 状态上报：`/snap` 的 DO `value` 为逻辑值，另附 `raw` 物理线圈原值；`status{"1","0"}` 按值映射文本，NC 通道直接按设备态配。

断电确认接线规范：

- 需要确认“断电”的通道，反馈必须用常闭辅助触点，且断线偏置落在“带电”侧（有信号 = 带电，DI=1）：这样 DI=0 才可能代表真断电。
- 普通常开运行触点下，设备停与反馈线断同为 0，软件无法区分；写后 DO 回读只证明写命令生效，不证明负载断电。
- 4 路型号不存在的 DI4~7 / DO4~7 缓存 `quality` 恒为 `Bad`。

行业对照：BACnet 的 Polarity、SCADA 的点级取反、物联网物模型的属性封装，做法一致——在点位层表达物理/逻辑映射，而不是让上层调用方记住接线方式。

### 4.8 外部控制入口

console（现场调试，语法固定）：

```text
telnet 127.0.0.1 9000
ctl do=0 1        # 逻辑语义：设备开/关；先回 OK accepted，确认完成后回 done
ctl release do=0  # 清除该路人工优先窗口，联动立即恢复纠偏
get snap          # 查看快照
```

HTTP API：`POST /api/v1/control`，body `{"cmd_id", "do", "power": "on"|"off"}`——`power` 为逻辑语义（受 `nc` 影响物理动作）；`cmd_id` 幂等键（同 id 同参数返回缓存回执，不同参数 409）；执行中再次请求 → 409 `device busy`；控制未运行 → 503；回执 `Status: done|error`，`Result: {do, power, actual_di}`。

报警联动：`LinkageController` 经 AppManager 注入的 executor 调控制链路（报警期间纠偏 DO，恢复按 `restore` 复位）；控制回路不可用时联动跳过、告警照常。

### 4.9 人工优先窗口

- 人工命令（console `ctl` / HTTP `ctl`，`request.manual=true`）写成功后（线圈写成功即算，回读失败不影响开窗与落盘），该路 DO 在 `manual_override_ms` 内处于人工优先，联动对其动作与恢复都跳过。
- 被跳过的恢复待办保留，窗口到期后补发；console `ctl release do=N` 可提前清除，`/snap` DO `override_until`（毫秒时间戳，0 = 无窗口）可查看。
- 联动下发不开启窗口（`manual=false`），窗口只由人工命令产生（console / HTTP 入口均属人工，含 HMI、ConfigTool；平台自动下发走 MQTT 通道（规划中，未实现），不计人工）；窗口内设备的最终值以最后一次人工命令为准。

### 4.10 并发与通讯自愈

- 控制口单总线锁（`bus_mutex_`）：execute / 轮询 / 重连串行，一次只执行一条命令；console 的 `ctl` 阻塞只影响该客户端。
- 锁拆分：缓存读取接口（`di`/`do_state`/`logical_do`/位图、`/snap`、联动读取）只持缓存锁（`cache_mutex_`），确认期间（最长 `confirm_timeout_ms`）不被总线锁阻塞。
- 通讯失败自愈：任一次读/写失败即把 DI/DO 缓存置 `Timeout`（值保留），并按 5s 限频关闭重开连接；恢复后打印一次日志，质量随下一次轮询恢复 `Good`；失败的写/确认仍按 `ControlResult` 错误码原样返回，不静默。
- 回读不一致标质：回读读成功但值与写入不符（短重试后仍不符）→ 该路 DO 缓存质量置 `Timeout`（值保留），待下一次 `poll_do` 校正；回读读失败仍走通讯失败自愈。
- 控制线程（DI 常态轮询）与确认轮询互斥：两者串行于同一总线锁，确认期间常态轮询阻塞等待，避免两处抢读同一从站。
- executor 可能阻塞至确认超时（默认 5s），联动纠偏线程需容忍该延迟。
- 采集与控制不同端口、不同线程、不同锁，互不阻塞。

### 4.11 控制侧实现状态

- 已完成：ControlLoop（写线圈 + 写后回读校验 + DI 确认 + 常态轮询 + 位图，4 路不存在通道 quality 恒 Bad）、console `ctl`、HTTP `POST /api/v1/control`（`power` on/off，无 value 兼容层）、上电恢复 `power_on`、`nc` 常闭换算、人工优先窗口、控制口通讯失败自愈、锁拆分。
- 待实施：脉冲/点动模式（按键式启停设备，现场设备均为保持型，2026-12-08 决定暂不实现）；MQTT 命令异步队列（accepted → done，禁止在通讯线程直接 `execute()`）。

## 5 告警与联动设计

### 5.1 模块定位与数据流

报警模块是数据采集与控制之上的独立层：

- 向下：只读 `SnapshotStore` 的全局最新值（拉模型），不依赖任何采集实现。
- 向上：输出报警事件（当前为打印 + SSE 推送，未来接平台上传）。
- 对控制：只通过注入的执行器下发 DO 命令，不直接引用 `ControlLoop`。

| 文件 | 职责 |
|---|---|
| `AlarmEvaluator.h/.cpp` | 规则解析（tag 名 → 点位 id）+ 纯判定逻辑：快照值 → 每规则等级；无线程、无 IO |
| `LinkageController.h/.cpp` | 收集带 linkage 的规则并执行：规则状态机 + 纠偏工作线程 |
| `AlarmService.h/.cpp` | 模块门面：拥有评估器与联动器，运行 500ms 扫描线程，向 AppManager 暴露 start/stop |

依赖方向：`AlarmService → AlarmEvaluator / LinkageController`；三者都不 include `bus/`、`control/` 的任何头文件，控制能力全部经 `std::function` 注入。

### 5.2 规则模型与配置

根级 `alarm` 数组（`AlarmRuleConfig`），每条规则 = 监控点位 + 条件 + 可选联动。寄存器级不再有 `limit` / `alarm` 键，旧根级 `linkage` 节已移除。

```json
"alarm": [
  {
    "code": 1001,
    "name": "temp_high",
    "label": "温度过高开排气扇",
    "tag": "temperature",
    "condition": { "type": "limit", "max": 80 },
    "delay": 10,
    "linkage": { "do_no": 2, "target": 1, "restore": true }
  },
  {
    "code": 1002,
    "name": "temp_low",
    "label": "温度过低",
    "tag": "temperature",
    "condition": { "type": "limit", "min": -20 }
  },
  {
    "code": 2001,
    "name": "water_leak_on",
    "label": "水浸报警断电",
    "tag": "di_status.water_leak",
    "condition": { "type": "status", "value": 1 },
    "delay": 0,
    "linkage": { "do_no": 0, "target": 1, "restore": true }
  }
]
```

| 字段 | 必填 | 默认 | 说明 |
|---|---|---|---|
| `code` | 启用规则必填 | — | 报警码，整数 1..999999，启用规则间全局唯一（上位机识别；停用规则可不填），SSE 事件 `code` 字段 |
| `name` | 是 | — | 英文标识，全局唯一（SSE 事件 `rule` 字段） |
| `label` | 否 | 空 | 中文显示名（SSE 事件 `rule_label` 字段） |
| `enable` | 否 | `true` | false 时不评估、不联动 |
| `delay` | 否 | `5` | 延时确认（秒，0~600）：条件持续满足满该时长才报警；`0` = 立即报警；恢复立即 |
| `tag` | 是 | — | 点位全名：`reg.name` / `reg.name.bit_name` / 计算点公式名 |
| `condition.type` | 是 | — | `"limit"` 或 `"status"` |
| `condition.max` / `condition.min` | 二选一 | — | limit：`max`=value>X 报高；`min`=value<X 报低；同写报错 |
| `condition.value` | status 必填 | — | `0` 或 `1`：位=1 / 位=0 时报警 |
| `linkage` | 否 | 无 | `{do_no, target, restore}` |
| `linkage.do_no` | 是 | — | 动作 DO 通道号 0..7，须在 control.do_channels 中存在 |
| `linkage.target` | 否 | `true` | 触发时写入的 DO 逻辑值（设备开/关；物理线圈值 = 逻辑 XOR nc，由 ControlLoop 换算） |
| `linkage.restore` | 否 | `true` | 恢复后是否写反向值复位 |

校验分两段：

- 加载期（`ModbusConfig::validate`）：name 非空且唯一；启用规则 code 为 1..999999 且不重复、delay 在 0~600、tag 非空；带 linkage 时须存在 control 节、do_no 范围与 DO 通道存在性；多条规则指向同一 do_no 且 target 相反 → 加载失败；目标相同 → 仅警告。
- 启动期（`AlarmEvaluator::start`）：tag 必须能在点表中解析；status 条件必须引用位点位。失败即 AppManager 启动失败。

### 5.3 判定规则与等级

| 条件 | 报警（触发） | 恢复 | 等级 |
|---|---|---|---|
| `limit.max = X` | `value > X` | `value <= X` | High（高） |
| `limit.min = X` | `value < X` | `value >= X` | Low（低） |
| `status.value = 1` | 位值 == 1 | 位值 == 0 | High（高） |
| `status.value = 0` | 位值 == 0 | 位值 == 1 | Low（低） |

- 一条规则只表达一个方向；两个方向都要报 → 各配一条规则（`temp_high` / `temp_low`）。
- 等级按电平判定（非边沿）；开机首轮评估即生效，无“首次仅建基线”逻辑。
- 同一点位可被多条规则监控（如 max 与 min 各一条），各规则独立状态。
- 状态按“启用规则序”索引（`states_` 与 `rules_` 同序），每条保存最近一次 Good 值和时间戳。
- 坏点冻结：Bad/Timeout 不参与判定，等级维持上一次 Good 判定结果（不产生“恢复”假事件），未确认计时同时重置。
- 延时确认（`delay` 秒，默认 5，0~600，0=立即）：条件须持续满足满 delay 才置等级并回调；期间条件恢复则重新计时；恢复立即、不走延时；等级切换先恢复旧告警，新告警重新确认。
- 变化才回调：等级与上次相同时静默更新 value/ts，不重复上报；回调带 `rule_index`（规则身份）与 `tag_id`（点位），锁外触发。
- 线程安全：`start()` / `evaluate()` / `active()` / `set_callback()` 均受同一互斥锁保护；当前由 AlarmService 单线程调用 evaluate，接口设计允许并发。

### 5.4 AlarmService（模块门面与扫描线程）

线程模型：1 个扫描线程，`cv.wait_for(500ms)` → `evaluator_->evaluate(values_())` → 循环；`values_` 由 AppManager 注入（通常包 `SnapshotStore::all()`），每次扫描取完整快照；评估器回调内串联两条动作：先 `event_cb_`（事件输出），再 `linkage_.on_alarm(state)`（驱动联动）。

启动逻辑：

1. 创建 `AlarmEvaluator` 并 `start(config, tags)`；规则解析失败视为致命错误（error 上抛，AppManager 启动失败）。
2. 若存在启用且带 linkage 的规则：未注入 executor/read_do（控制回路未运行）→ 打印“联动未启动：控制回路不可用”，报警照常运行；已注入 → `linkage_.start(config, executor, read_do, manual_override)`。
3. 设置评估器回调，启动扫描线程。

停止逻辑（顺序敏感）：置停止标志 → 唤醒并 join 扫描线程 → `linkage_.stop()`（join 纠偏线程）。必须在控制回路停止之前调用（联动线程内会调用 executor），AppManager 的 stop 顺序保证这一点。

### 5.5 LinkageController（现场联动）

规则收集（start 时一次性完成）：从 `config.alarm_rules()` 收集 `enable && has_linkage` 的规则，保存 `Rule { cfg 指针, rule_index, active, restore_pending, fail_count, next_try_ms }`（后两项用于失败退避）。do_no 范围与 DO 通道存在性已在 `ModbusConfig::validate` 校验，此处不再解析名称。启动时打印每条规则的注册信息。

状态机：`None ⇄ Active`，等级 != None 进入 Active，等级 == None 回到 None（`restore=true` 时置 `restore_pending`）。

- 单方向规则触发时等级恒为 High 或 Low，联动只看 `level != None`，不再区分触发等级。
- `on_alarm()`：按 `rule_index` 匹配规则（加锁、不阻塞、不执行任何 IO）；状态变化时唤醒纠偏线程。
- 同一 DO 被多条规则驱动：目标值相反的组合加载期直接拒绝（同时 active 会导致反复互写震荡）；目标值相同允许（警告），且某规则复位前会检查同 DO 无其他规则告警中，避免恢复脉冲覆盖。

纠偏线程（每 500ms 一轮）：

1. 锁内收集候选：`active` 规则（target 值）与 `restore_pending` 规则（反向值）；收集时不消费 pending。
2. 锁外逐条执行：人工优先窗口内跳过（pending 保留）；恢复候选先复核仍在待复位且未重新告警、同 DO 无其他规则 active；再 `read_do(do_no)`。
3. 质量 Good 且值已等于目标 → 跳过不下发（报警保持期间只核对，不刷写）；否则 `executor(ControlRequest{cmd_id++, do_no, target})`，最多阻塞到 DI 确认超时（默认 5s）。
4. 打印结果：`[联动] <规则名> 动作|复位 DO<n> -> <0|1> ok=<0|1> di=<值> [err=<码>] [retry=<失败次数>]`。

恢复语义：

- `restore=true`：报警恢复后写反向值复位；待办只在复位成功（或 DO 已在目标位）后消费——人工优先窗口跳过、写失败都会保留，按失败次数退避补发（2s/5s/15s/60s）。
- `restore=false`：报警恢复不动作，DO 保持触发时的值（现场设备可能需要人工确认后手动关闭）。

### 5.6 注入接口（AppManager 负责接线）

| 接口 | 类型 | 提供者 | 用途 |
|---|---|---|---|
| `ValuesSource` | `std::function<std::vector<PointValue>()>` | `snap_.all()` | 拉取全局快照 |
| `EventCallback` | `std::function<void(const AlarmState&)>` | AppManager 打印 lambda（同时 `api_.push_alarm`） | 报警事件输出 |
| `Executor` | `std::function<ControlResult(const ControlRequest&)>` | `control_.execute` | 下发 DO 命令 |
| `DOStateRead` | `std::function<ControlIoValue(uint8_t)>` | `control_.logical_do` | 读取 DO 逻辑态（联动按逻辑值比对） |
| `ManualCheck` | `std::function<bool(uint8_t)>` | `control_.manual_override_until(do) > 0` | 人工优先窗口检查（窗口内跳过该路纠偏与恢复） |

约束：

- `config`、`tags` 的寿命必须长于 AlarmService（AppManager 成员，天然满足）。
- executor/read_do 仅在控制回路运行时可注入；缺失时联动跳过、报警照常。
- `execute()` 会阻塞到 DI 确认超时，绝不在采集/通讯线程调用——调用者为联动纠偏线程、console/HTTP 控制入口。
- 报警事件由 AppManager 打印（`[告警] 等级 code 规则名 点位 = 值`）并推入 ApiServer（SSE `event: alarm`，新连接先补发历史）；console 暂不提供报警查询。

### 5.7 运行行为示例

demo 规则：`temp_high` max=80 → DO2（restore=true）；`water_leak_on` status=1 → DO0（restore=true）。

```text
[联动] 规则 温度过高开排气扇: 报警 -> DO2=1，恢复复位        ← 启动注册
[联动] 规则 水浸报警断电: 报警 -> DO0=1，恢复复位
[告警] 高 1001 温度过高开排气扇 温度 = 85
[联动] 温度过高开排气扇 动作 DO2 -> 1 ok=1 di=1
[告警] 恢复 1001 温度过高开排气扇 温度 = 75
[联动] 温度过高开排气扇 复位 DO2 -> 0 ok=1 di=0
[告警] 高 2001 水浸报警断电 DI状态.水浸 = 1
[联动] 水浸报警断电 动作 DO0 -> 1 ok=1 di=1
```

稳态期间无重复输出（已到位跳过 + 变化才回调）。

### 5.8 已知限制与后续方向

v1 限制（经确认接受）：

- 无迟滞（回差）：delay 可滤除短时抖动，但数值在阈值边界持续抖动时仍会来回切换。
- 同 DO 多规则（目标相同）：复位暂缓到无告警规则，动作以最后下发为准。
- DI 确认失败（写成功但反馈不符）不重试：do_cache 已是目标值，下一轮不再下发。
- 失败退避重试：联动执行失败（动作/复位）按连续失败次数退避 2s/5s/15s/60s（无总次数上限，通讯恢复后自动补发），每次失败日志带 `retry=N`；成功或在目标位后清零。
- 联动执行与 DI 轮询共用 ControlLoop 总线锁（`bus_mutex_`），确认期间缓存读取走独立锁（`cache_mutex_`）不受影响；主线程打印仅在总线事务上可能短暂停顿（最长确认超时）。

后续方向：迟滞（deadband）待现场需求；平台上传（事件回调替换为上传实现，`active()` 可供全量快照查询）；MQTT 下行命令可复用同一 executor/异步队列模式。

## 6 对外接口设计

### 6.1 HTTP 服务通用约定

SiteKeeper 内置 HTTP/SSE 服务，供平台、HMI、第三方系统直连。

| 项目 | 约定 |
|---|---|
| 监听地址 | `0.0.0.0:<port>`，默认端口 9100（配置根节 `api.port`） |
| 传输 | 明文 HTTP（非 TLS），JSON 编码 UTF-8 |
| 时间戳 | 均为 epoch 毫秒（int64）。点位 `ts` 为采集/计算时间；回执 `Timestamp` 为服务端生成回执时刻 |
| 数值 | `value` 为变换后的工程值；`raw` 为寄存器原始值 |
| 质量 | `quality` 取 `"Good"` / `"Timeout"` / `"Bad"` 三值；无数据点位 `value=0, quality="Bad", ts=0` |
| 错误体 | 非 2xx 响应统一为 `{"Status":"error","Message":"<原因>"}` |

认证（可选）：配置 `api.token` 非空时启用，所有端点（含 SSE）必须携带令牌，否则返回 401；请求头 `Authorization: Bearer <token>`，或查询参数 `?token=<token>`（浏览器 EventSource 无法设置请求头时使用）；`api.token` 为空（默认）时免认证。

配置项（`api` 根节，存在即启用）：

```json
{ "api": { "port": 9100, "token": "", "stream_interval_ms": 1000, "max_clients": 2 } }
```

| 字段 | 默认 | 说明 |
|---|---|---|
| `port` | 9100 | 监听端口（1~65535） |
| `token` | "" | 空 = 免认证 |
| `stream_interval_ms` | 1000 | SSE 快照推送周期，最小 200 |
| `max_clients` | 2 | SSE 最大并发连接数（1~64），超出返回 503；受线程池上限约束，实际并发不超过 3（4 线程中始终留 1 路给 REST） |

### 6.2 端点一览

| 方法与路径 | 用途 |
|---|---|
| `GET /api/v1/hello` | 服务信息（Service/Version/Ports/Points/Control/Timestamp），连通性与版本探测 |
| `GET /api/v1/control` | DO/DI 通道定义（model、do[]、di[]），通道名称随站点配置，调用方不得硬编码 |
| `GET /api/v1/alarm` | 报警规则配置（count、rules[]） |
| `GET /api/v1/config` | 下载正在使用的配置文件原文（body 即 JSON 文本本身） |
| `PUT /api/v1/config` | 上传配置文件（校验后保存，重启生效） |
| `GET /api/v1/snap` | 快照拉取（points / computed / control） |
| `GET /api/v1/sysinfo` | 网关系统资源快照 |
| `GET /api/v1/stream` | SSE 实时推送（`event: snap` + `event: alarm`） |
| `POST /api/v1/control` | 控制指令（同步回执，带幂等保护） |
| `GET /api/v1/ctl/{cmd_id}` | 查询控制回执缓存 |

`GET /api/v1/control` 字段说明：

| 字段 | 说明 |
|---|---|
| `model` | 模块型号；空串 = 默认 8 路设备；`ZQWL-IO-CN1R4` = 4 路 |
| `do[]` / `di[]` | 仅列出配置中定义过的通道；`do_no`/`di_no` 即路号索引（0 起） |
| `name` / `label` | 英文标识 / 中文显示名（label 可空，显示时回退 name） |
| `status` | DO/DI 通道状态显示文本（`"1"` = 值 1，`"0"` = 值 0；可空，显示回退 1/0） |
| `power_on` | 该路上电恢复策略（逻辑语义）：`off` / `on` / `last` |
| `nc` | 常闭接线；`true` = 逻辑开对应线圈断开，物理线圈值 = 逻辑值 XOR `nc` |
| `confirm` | 反馈确认：`di` 为反馈路号，`status` 为设备逻辑开时的 DI 期望；未配置反馈时无此字段 |

无 `control` 配置节时返回 `{"model":"","do":[],"di":[],...}`（200）；控制未运行时本接口仍可查询（元数据与运行状态无关）。

`GET /api/v1/alarm` 字段说明：`count` 规则条数；`rules[]` 按配置顺序列出全部规则（含停用规则），字段与根级 `alarm` 配置一致（code / name / label / enable / delay / tag / condition / linkage）。无 `alarm` 配置时返回 `{"count":0,"rules":[],"timestamp":...}`（200）。

### 6.3 快照与 SSE 推送

`GET /api/v1/snap` 响应结构：

```json
{
  "seq": 42,
  "ts": 1796663304096,
  "points": [
    { "id": 0, "name": "temperature", "label": "温度", "value": 230000.0,
      "raw": 23.0, "quality": "Good", "unit": "℃", "ts": 1796663303900 }
  ],
  "computed": [
    { "id": 2, "name": "env_index", "label": "环境指数", "value": 300000.0,
      "raw": 300000.0, "quality": "Good", "unit": "", "ts": 1796663303900 }
  ],
  "control": {
    "di_mask": 16,
    "do_mask": 4,
    "di": [ { "value": 0, "quality": "Good", "ts": 1796663303510 } ],
    "do": [ { "value": 0, "quality": "Good", "ts": 1796663303510, "name": "ac1", "label": "空调1" } ]
  }
}
```

| 字段 | 说明 |
|---|---|
| `seq` | API 帧序号（服务端每次生成自增），用于判断帧新旧 |
| `ts` | 本帧生成时刻（root 级） |
| `points[]` / `computed[]` | 采集点 / 边缘计算点；`id` 为点位编号，`ts` 为采集时间 |
| `control` | 控制未运行时为 `null` |
| `control.di_mask` / `do_mask` | 8 路位图（bit0 = 0 路）；`do_mask` 为逻辑位图（已按 nc 换算） |
| `control.di[]` / `do[]` | 固定 8 项（逻辑路数），`value` 为 0/1（DO 为设备逻辑值，另附 `raw` 物理线圈原值）；已配置通道附带 `name`/`label`；DO 另有 `override_until`（人工优先窗口到期毫秒时间戳，0 = 无窗口） |

`ZQWL-IO-CN1R4` 物理只有 4 路，高 4 路恒为 0。

`GET /api/v1/stream`：响应 `Content-Type: text/event-stream; charset=utf-8`，服务端主动推送，单连接可同时接收快照与告警。

- `event: snap`：快照帧，字段与 `/api/v1/snap` 完全相同；连接建立后立即发送首帧（含补发的历史报警，报警先于快照），之后按 `stream_interval_ms` 周期推送。
- `event: alarm`：告警等级变化（事件驱动，仅变化时推送），字段含 `code` / `rule` / `rule_label` / `tag_id` / `name` / `label` / `level`（`"high"` / `"low"` / `"restore"`）/ `value` / `ts`。
- 报警环形队列保留最近 64 条：新连接建立时先补发队列内历史报警，再推实时。
- 服务端空闲 15 秒发送注释帧 `: ping`（客户端应忽略）。
- 并发上限 `max_clients`（且不超过线程池-1 = 3），超出返回 503（错误体 `stream clients limit`）；客户端断开后服务端自动清理；断线重连会丢失中间快照帧，报警可经环形队列补发（最多 64 条）。

### 6.4 控制指令与幂等

`POST /api/v1/control` 请求：`{"cmd_id": "...", "do": 2, "power": "on"}`。

| 字段 | 必填 | 说明 |
|---|---|---|
| `cmd_id` | 是 | 发送方生成的幂等键（≤64 字符，推荐 UUID），原样带回 |
| `do` | 是 | DO 路号 0~7 |
| `power` | 是 | `"on"` = 设备开 / `"off"` = 设备关（继电器实际动作受通道 `nc` 配置影响） |

成功回执（HTTP 200）：`{"CommandId":"...","Status":"done","Message":"ok","Result":{"do":2,"power":"on","actual_di":1},"Timestamp":...}`。`Result.actual_di` 仅配置了反馈 DI 的通道才出现；执行失败（写失败/反馈超时等）HTTP 仍为 200，`Status="error"`。

| Message | 含义 | HTTP |
|---|---|---|
| ok | 成功 | 200 |
| control not running | 控制回路未启动 | 503 |
| invalid param | 参数非法（字段缺失/路号越界等） | 400 |
| write failed | 写线圈失败 | 200（Status=error） |
| do readback failed | 写后 DO 回读校验失败 | 200（Status=error） |
| di read failed | 反馈 DI 读取失败 | 200（Status=error） |
| execution timeout | 反馈确认超时 | 200（Status=error） |
| id conflict | 同 cmd_id 但参数不同 | 409 |
| device busy | 另一条指令执行中 | 409 |
| unauthorized | 令牌缺失/错误 | 401 |

幂等语义：缓存最近 64 条回执，TTL 10 分钟；同 `cmd_id` 同参数重发直接返回缓存回执（`Timestamp` 不变），不重复执行；同 `cmd_id` 不同参数返回 409 `id conflict`；无反馈 DI 的通道指令毫秒级完成，`device busy` 很难触发。

人工优先窗口：HTTP 控制指令视为人工命令（`request.manual=true`），写成功后该路 DO 开启人工优先窗口（时长 `control.manual_override_ms`，默认 10 分钟，0 = 关闭）；窗口内报警联动对该路 DO 的动作与恢复都会被跳过；当前窗口可从 `/api/v1/snap` 的 `control.do[].override_until` 查看。

`GET /api/v1/ctl/{cmd_id}`：返回该 `cmd_id` 的缓存回执（HTTP 200，格式同成功回执）；不存在或已过期返回 404 `{"Status":"error","Message":"not found"}`。

### 6.5 系统资源与配置文件读写

`GET /api/v1/sysinfo`：网关自身的资源快照。CPU 占用需约 200ms 采样窗口，响应约有 0.2s 延迟，建议客户端轮询间隔 ≥1s。

| 字段 | 说明 |
|---|---|
| `timestamp` | 响应时刻（epoch ms） |
| `uptime_s` | 系统运行时长（秒） |
| `cpu.percent` / `cpu.cores[]` | 总体 / 每核 CPU 占用率（%）；Windows 下 `cores` 为空数组 |
| `mem.total_kb` / `avail_kb` / `percent` | 物理内存总量 / 可用 / 占用率 |
| `disk.path` | 统计挂载点：OpenWrt 为 `/overlay`（失败回退 `/`），Windows 为 exe 所在盘 |
| `disk.total_kb` / `free_kb` / `percent` | 磁盘总量 / 可用 / 占用率 |
| `load[3]` | 1/5/15 分钟负载（Windows 下为 0） |
| `procs` | 进程/线程总数（取自 /proc/loadavg）；Windows 下不返回该字段 |

读取失败返回 500，错误体 `{"Status":"error","Message":"sys read failed: ..."}`。

配置文件读写：

- `GET /api/v1/config`：返回网关正在使用的配置文件原文（`modbus_config.json`，body 即 JSON 文本本身，无包装对象），`Content-Type: application/json; charset=utf-8`；读取失败返回 500 `{"Status":"error","Message":"read config failed"}`。
- `PUT /api/v1/config`：body 为配置文件原文（上限 1 MiB）。网关先写入临时文件并完整校验（JSON 解析 + 配置校验 + 点表编译），通过后原文件备份为 `.bak` 并替换，重启后生效，与 console `put config` 语义一致；校验失败保留原文件不动。成功返回 `{"Status":"saved","Bytes":4831,"Message":"restart to apply"}`；400 表示 body 为空 / 超过 1 MiB / 配置校验失败，500 表示临时文件写入或替换失败。

### 6.6 HTTP 状态码汇总

| 码 | 场景 |
|---|---|
| 200 | 成功；控制执行失败（Status=error）也走 200 |
| 400 | 请求体 JSON 非法 / 字段缺失 / 路号或取值越界 |
| 401 | 令牌缺失或错误 |
| 404 | 回执缓存未命中 |
| 409 | id conflict / device busy |
| 500 | config 读写失败 / sys 采集失败 |
| 503 | 控制未运行（control）/ SSE 并发超限（stream） |

### 6.7 console 命令行

console 为内置 TCP 控制台，默认端口 9000，配置于 `app_config.json` 的 `console` 节（`enabled` / `port`）。

```text
telnet 127.0.0.1 9000
get snap            # 全部点位最新值（固定列宽对齐）
ctl do=0 1          # 控制 DO；先回 OK accepted，DI 确认后回 done
ctl release do=0    # 清除该路人工优先窗口
help                # 命令列表
```

console 与 API 同为逻辑语义；需要核对物理线圈原值时看 HTTP `GET /api/v1/snap` 中 DO 的 `raw` 字段。console 暂不提供报警查询。

### 6.8 MQTT 控制指令（规划，未实现）

参照平台链路：PlatformManager → DataPlatform（SignalR + Redis）→ RGMqttClientService（MQTT）→ 设备。设计原则：完全对齐平台现有协议（信封 `{id, cmd, params}`、MQTT 主题、字段大小写、状态词表）；设备侧只产生 `ack` / `done` / `error` 三种状态，`accepted`、`sent` 由平台生成；console、未来 HTTP、MQTT 共用同一控制内核与状态机，MQTT 只做协议适配。

| 方向 | 主题 | 说明 |
|---|---|---|
| 下行 | `{root}/{owner}/{catalog}/{deviceId}/down` | 不含功能段，功能在内层 `cmd` 字段 |
| 上行 | `.../up/ack` | 受理回执 |
| 上行 | `.../up/response` | 执行结果（兼容 `cmdres`） |
| 上行 | `.../up/data` | 实时数据（离线判定依赖，周期 5~10s < 平台 120s） |

QoS1；root 默认 `qdrgdz`。下行外层由平台发布，网关先反序列化外层、再解析 `payload` 字符串：

```json
{
  "commandId": "<平台GUID>",
  "owner": "rgdz",
  "catalog": "SKGW",
  "deviceId": "sk-001",
  "function": "cmd",
  "payload": "{\"id\":\"<同commandId>\",\"cmd\":\"modbus_command\",\"params\":[...]}",
  "timestamp": "..."
}
```

内层支持两种 `cmd`：`modbus_command`（平台标准，必做；`params` 为 `[{name, address, type, value, op, bo, autoreset}]`，`op:"w"` 按地址映射写 DO、`autoreset:true` 视为脉冲，`op:"r"` 返回映射点的当前值列表）与 `ctl`（网关简版，HMI/第三方直连用；`params` 为 `[{"do":3,"value":1}]`）。地址映射放在网关配置的设备模板 `mqtt.ctl_map`（`{address, do, pulse, on_value}`），未映射地址直接回 `error`（不落总线）。

上行回执字段为 PascalCase：

```json
{"CommandId":"...","DeviceId":"sk-001","Status":"ack","Result":"accepted","Timestamp":1733...}
{"CommandId":"...","DeviceId":"sk-001","Status":"done","Message":"ok",
 "Result":[{"name":"do0","address":7217,"type":"UINT16","value":1,"op":"w"}],"Timestamp":...}
```

失败时 `Status:"error"`，`Message` 取 `device busy` / `invalid param` / `write failed` / `do readback failed` / `di read failed` / `execution timeout`；`Result` 超过 8KB 不发（平台会丢弃并告警）。

执行与可靠性规则：

- 流程：解析校验 → 幂等查重 → DO 忙锁 → 立即 `ack` → 写 → DO 回读校验 → DI 回读确认（默认 2s，可配）→ `done`；任一步失败 → `error`。
- 设备侧执行超时默认 5s，必须显著小于平台 60s 指令超时与 UI 120s 等待上限。
- 幂等：缓存最近 64 条 `commandId` 的结果（TTL 10 分钟），重复下发只重发缓存回执，不重复执行。
- 忙锁：单个 DO 同时只允许一条指令，忙则 `error "device busy"`；与平台设备锁形成双保险。
- `commandId` 一律取内层 `id`（与外层 `commandId` 相同），回执原样带回。

与现有入口的关系：console `ctl do=n value=v`、`POST /api/v1/control {"cmd_id","do","power"}`、MQTT 下行统一映射为内部任务 `ControlJob{cmdId, do, value, pulse}`，走同一执行器和状态机；各入口的 value/power 均为设备逻辑语义，`nc` 物理换算只在 ControlLoop 执行；console / HTTP 均属人工命令（写成功即开窗），MQTT 为平台自动通道（`manual=false`，不开窗，2026-12-09 决策）；`pulse`（点动）暂缓（2026-12-08 决定）；`cmd_id` 来源分别为 console 自动生成、HTTP 客户端传入、MQTT 平台 `commandId`；动环数据/历史仍走 `up/data`、`up/history`，与控制链路解耦。

平台侧配置要点：平台设备目录建网关模板 Catalog=SKGW，动作命令按 `modbus_command` 写触发寄存器，由 `ctl_map` 映射到 DO；平台 OFFLINE_TIMEOUT=120s，网关 `up/data` 周期建议 5~10s；平台设备锁 + 网关 DO 忙锁双保险。

## 7 数据结构清单

以源码为准，仅列 `struct`（不含 class / enum）。模块内部使用的嵌套结构单独标注“内部”；函数内局部 struct 不计（如 console `Row`、linkage `Candidate`）。

### 7.1 tag（点表与配置）

| 文件 | 结构体 | 说明 |
|---|---|---|
| ModbusConfig.h | `BitConfig` | 状态寄存器内的位定义，一个寄存器可展开出多个点位 |
| ModbusConfig.h | `TransformConfig` | 值变换配置（formula / bcd） |
| ModbusConfig.h | `RegisterConfig` | 寄存器点位配置（类型、字节序、小数位、位表、变换） |
| ModbusConfig.h | `BlockConfig` | 读块配置（起始地址、长度、寄存器列表） |
| ModbusConfig.h | `ChannelConfig` | 从站通道配置（slave_id、块列表） |
| ModbusConfig.h | `AlarmCondition` | 报警条件：阈值（max 或 min 二选一）或位状态（0/1） |
| ModbusConfig.h | `LinkageAction` | 联动动作：报警期间纠偏 DO，恢复按 restore 复位 |
| ModbusConfig.h | `AlarmRuleConfig` | 根级报警规则（code/name/label/enable/delay/tag/condition/linkage） |
| ModbusConfig.h | `FormulaConfig` | 边缘计算公式：多输入合成新点位 |
| ModbusConfig.h | `PortConfig` | 串口 / TCP 端口配置（连接参数、轮询周期、响应超时、通道集合） |
| TagDef.h | `TagDef` | 运行期点表条目（id、reg、channel_id、reg_addr、bit_index） |
| TagDef.h | `TagTable` | 编译后的点表容器，下标即 TagDef::id |
| TagCompiler.h | `ComputedTagDef` | 计算点位定义（id 接在采集点之后，输入已解析成 id） |
| TagCompiler.h | `CompiledTags` | 点表编译结果（全局点表 + 按通道索引 + 计算点 + name_to_id 点位全名映射） |

### 7.2 app（应用装配与对外配置）

| 文件 | 结构体 | 说明 |
|---|---|---|
| AppConfig.h | `ConsoleConfig` | console 节（enabled、port） |
| AppConfig.h | `ApiConfig` | api 节（enabled、port、token、SSE 参数） |

### 7.3 alarm（告警）

| 文件 | 结构体 | 说明 |
|---|---|---|
| AlarmEvaluator.h | `AlarmState` | 告警事件/状态（rule_index、tag_id、level、value、ts_ms） |
| AlarmEvaluator.h | `Rule`（内部） | 评估器内部规则绑定（点位 id、条件、状态） |
| LinkageController.h | `Rule`（内部） | 联动内部规则（配置引用、active / restore_pending、失败退避计数） |

### 7.4 api（HTTP/SSE 对外接口）

| 文件 | 结构体 | 说明 |
|---|---|---|
| ApiServer.h | `CacheEntry`（内部） | 控制回执缓存条目（cmd_id 幂等，TTL 10 分钟） |

### 7.5 bus（采集引擎与 Modbus 客户端）

| 文件 | 结构体 | 说明 |
|---|---|---|
| ModbusClient.h | `SerialSettings` | 串口参数（波特率、数据位、校验、停止位、解析结果 valid/error） |
| Formula.h | `FormulaVar` | 公式变量（变量名 + 数值） |
| AcquisitionEngine.h | `RegGroup` / `BlockPlan` / `ChannelPlan`（内部） | 采集计划：寄存器组、块计划（含失败退避 fail_count/next_try_ms）、通道计划 |

### 7.6 console（TCP 行命令控制台）

无文件级结构体（`handle_line` 内局部 `Row` 仅用于列对齐，不计）。

### 7.7 control（DO/DI 控制回路）

| 文件 | 结构体 | 说明 |
|---|---|---|
| ControlConfig.h | `DOChannelConfig` | DO 通道配置（do_no、命名、power_on、nc、status{"1","0"}、DI 确认参数） |
| ControlConfig.h | `DIChannelConfig` | DI 通道配置（di_no、命名、status 文本） |
| ControlConfig.h | `ControlConfig` | 控制回路整体配置（端口、slave、型号、di_poll_interval_ms、confirm_poll_interval_ms、manual_override_ms、通道表） |
| ControlTypes.h | `ControlIoValue` | DO/DI 运行值（value、quality、ts_ms） |
| ControlTypes.h | `ControlRequest` | 平台 → 控制命令（cmd_id、do_no、target、manual） |
| ControlTypes.h | `ControlResult` | 控制 → 平台结果（cmd_id、ok、actual_di、err_code） |

### 7.8 snap（快照与计算）

| 文件 | 结构体 | 说明 |
|---|---|---|
| PointValue.h | `PointValue` | 单点位运行值（raw / value / quality / ts_ms） |
| PointValue.h | `AcquisitionFrame` | 采集帧：seq、ts、采集点位（不含计算点） |

### 7.9 sys（系统监控）

| 文件 | 结构体 | 说明 |
|---|---|---|
| SysMonitor.h | `SysStatus` | 系统资源快照（CPU/内存/磁盘/负载/运行时长、disk_path、procs） |
| SysMonitor.cpp | `CpuSample`（内部） | CPU 占用率采样的中间结构（Win/Linux 各一份） |

### 7.10 common

无结构体，仅共享枚举（如 `Quality`）。

## 8 构建、运行与测试

### 8.1 构建

```bat
call "...\VC\Auxiliary\Build\vcvars64.bat"
cmake --build D:\sitekeeper\out\build\x64-Debug
```

- Ninja 生成器，构建目录 `out/build/x64-Debug`，产物在 `out/Debug/`。
- 改动头文件里的结构体成员后，如遇启动时莫名的堆断言崩溃，先 `--clean-first` 全量重编（增量构建会留下旧布局的 .obj）。

### 8.2 本地模拟器

```bat
out\Debug\modbus_sim.exe
```

- 同时监听 `127.0.0.1:1502` 和 `1503` 两个 Modbus TCP 从站（数据不同）。
- 寄存器每请求递增（状态位/温度/电流），电压/功率为固定浮点（CDAB/ABCD 混用，便于验证字节序）。
- 8 路线圈（DO）+ 8 路离散输入（DI），DI 跟随 DO（执行器反馈模拟）。
- 收到写线圈（05/0F）时打印线圈号、值，以及 `DO=xxxxxxxx DI=xxxxxxxx` 位图（bit0 在最左）。

### 8.3 运行

```bat
sitekeeper [配置文件] [运行秒数] [do_no] [0|1]
out\Debug\sitekeeper.exe out\control_test.json 5 0 1
```

- 前两个参数：配置、运行秒数（demo 循环，非守护进程）。
- 后三个参数可选：发起一次控制命令并打印 `ControlResult`。
- 配置路径解析：先按给定路径，找不到则在可执行文件上溯 8 层目录中查找。
- demo：modbus 配置含根级 alarm 规则节；`app_config.json` 含 console / api 节。

### 8.4 验证记录

| 日期 | 内容 | 结果 |
|---|---|---|
| 2026-12-06 | reconfigure + clean build（src 移动后 GLOB 缓存刷新） | 0 错误 |
| 2026-12-06 | demo 26s：电压高/低/恢复 ×3 循环（寄存器级 limit/linkage 旧模型） | 告警与动作各一次/变化，DO2 复位、DO1 保持 |
| 2026-12-06 | local 6s 回归 | 0 告警/联动输出，BCD 123456、功率 12.34 正常 |
| 2026-12-06 | 错误配置：规则引用不存在的寄存器 | 启动失败，报错 `通道 'c1' 中找不到寄存器 name 'vv'` |
| 2026-12-08 | 根级 alarm 规则重构（寄存器级 limit/alarm 与根级 linkage 移除） | 代码完成，待构建与真机回归 |
| 2026-12-08 | 规则增加 code、delay 延时确认 | 代码完成，待构建与回归 |
| 2026-12-09 | 联动失败退避、同 DO 反向 target 加载期拦截、恢复前置同 DO active 检查；控制侧回读短重试与锁拆分 | 构建通过，ctest 26 项全部通过 |
| 12-05 记录 | 双端口采集合并进快照无互抹、preset 回退、DO 写入 + DI 确认、DO/DI 位图 | 已验证；OFF 确认修复构建后需补一次回归验证 |

## 9 完成度与后续路线

### 9.1 已完成

- 配置解析/校验、通道 id 自动分配、byte_order preset（三级回退）。
- 点表编译（bits 展开、by_channel 索引）、编译点表打印。
- 多端口采集引擎（独立线程、批量读、解码、质量码、整帧回调）与 SnapshotStore 合并。
- 公式引擎（mathexpr 求值，非有限结果置 Bad）、断线重连（连续整轮失败 3 次 → close + 5s/30s 退避重开）。
- ControlLoop（写线圈 + 写后回读校验 + DI 确认 + 常态轮询 + 位图）、上电恢复、nc 常闭换算、人工优先窗口、通讯失败自愈、锁拆分。
- 告警判定/服务/现场联动（根级 alarm 规则、delay 延时确认、联动失败退避、同 DO 冲突拦截）。
- console（TCP 行命令：get snap / ctl / help）与 HTTP/SSE API。
- BCD 解码、OFF 确认修复。
- 模拟器（双从站 + DO/DI 镜像 + 控制数据打印）。

### 9.2 待办（按依赖排序）

1. decimals 舍入：与上传一起做（格式化的最后一步）。
2. 通讯模块（MQTT）：上传用 `SnapshotStore.all()` + TagTable 元数据；控制命令入口需异步队列（accepted → done），禁止在通讯线程直接 `execute()`。
3. OfflineCache：目前为壳，依赖上传失败路径。
4. 防抖/迟滞：告警等级按瞬时值判定，待现场需求。
5. 仪器指令 / autoreset（脉冲/点动）：最后做，等平台下行协议明确；现场设备均为保持型，暂不实现。
6. DI 确认失败重试、联动上传实现等后续方向。

### 9.3 已知问题与遗留

- `states_register` 解析后未使用（遗留字段）。
- `version` 未校验（仅信息）。
- bits 点位的 `BitConfig::name`/`label` 未进入 TagDef（打印时从 `reg->bits` 查找；上传/报警需要时再扩展 TagCompiler）。
- demo 告警规则未监控公式点；需要验证时可加一条 `min` 规则。
- 规划目录名（`loop/`、`cache/`、`rules/`）与实际目录（`control/`、`snap/` 等）不一致。

## 附录 A 关键代码索引

| 内容 | 文件 |
|---|---|
| 配置结构体与枚举 | `src/tag/ModbusConfig.h` |
| 配置解析 / preset 回退 / 校验 | `src/tag/ModbusConfig.cpp` |
| 点表编译 | `src/tag/TagCompiler.cpp` |
| 运行期 tag 定义 | `src/tag/TagDef.h` |
| 采集计划与轮询 | `src/bus/AcquisitionEngine.cpp` |
| 寄存器解码（含 BCD） | `src/bus/Decode.cpp` |
| 公式接口与编译缓存 | `src/bus/Formula.cpp` |
| Modbus 帧层 | `src/bus/ModbusClient.cpp` |
| 运行值 / 帧结构 | `src/snap/PointValue.h` |
| 快照合并 | `src/snap/SnapshotStore.cpp` |
| 离线缓存（壳） | `src/snap/OfflineCache.h` |
| 控制配置结构 | `src/control/ControlConfig.h` |
| 控制类型（IO 值 / 请求 / 结果） | `src/control/ControlTypes.h` |
| 控制回路（写线圈 + 确认 + 轮询） | `src/control/ControlLoop.cpp` |
| 告警判定 | `src/alarm/AlarmEvaluator.cpp` |
| 告警服务门面 | `src/alarm/AlarmService.cpp` |
| 现场联动 | `src/alarm/LinkageController.cpp` |
| console 服务（含 ctl） | `src/console/ConsoleServer.cpp` |
| HTTP API（含 SSE 与控制） | `src/api/ApiServer.cpp` |
| 系统资源监控 | `src/sys/SysMonitor.cpp` |
| 组装接线（注入 executor / 轮询线程） | `src/app/AppManager.cpp` |
| 对外配置（console / api 节） | `src/app/AppConfig.h` |
| 程序入口 / CLI | `src/sitekeeper.cpp` |
| 模拟器（双从站 + DO/DI 镜像） | `tools/modbus_sim.cpp` |

## 附录 B 最小配置示例（单端口采集 + 控制）

```json
{
  "version": "1.0",
  "byte_order_presets": { "FLOAT": "CDAB" },
  "ports": [
    {
      "port_label": "A",
      "port_name": "127.0.0.1:1502",
      "port_settings": "tcp",
      "poll_interval_ms": 1000,
      "channels": [
        {
          "name": "模拟设备",
          "slave_id": 1,
          "blocks": [
            {
              "start_addr": 2,
              "length": 2,
              "registers": [
                { "offset": 0, "length": 2, "name": "电压", "type": "float", "unit": "V" }
              ]
            }
          ]
        }
      ]
    }
  ],
  "control": {
    "port_label": "C",
    "port_name": "127.0.0.1:1503",
    "port_settings": "tcp",
    "slave_id": 1,
    "di_poll_interval_ms": 1000,
    "do_channels": [
      { "do_no": 0, "name": "开关1", "confirm": { "di": 0, "status": "on" }, "confirm_timeout_ms": 2000 }
    ],
    "di_channels": [
      { "di_no": 0, "name": "反馈1", "status": { "1": "运行", "0": "停止" } }
    ]
  }
}
```

## 附录 C 硬件通讯协议参考

控制回路的 DO/DI 通道对应现场串口继电器控制器，协议细节见 `docs/` 下两份协议文档：

| 文档 | 对应型号 | 说明 |
|---|---|---|
| 8路串口继电器控制器_通讯协议_智能体版.md | 默认 8 路（`model` 留空） | 8 路线圈（DO）+ 8 路离散输入（DI），FC02 读 8 点 |
| 4路串口继电器控制器_通讯协议_智能体版.md | `ZQWL-IO-CN1R4` | 4 路，FC02 只读 4 点，DO 仅 0~3；不存在的通道缓存 `quality` 恒为 `Bad` |

本报告不重复协议报文细节，接线与寄存器地址以对应协议文档与现场配置为准。

—— 本报告由 `docs/` 下各功能模块设计报告整理，字段与行为细节以各模块设计文档及源码为准。
