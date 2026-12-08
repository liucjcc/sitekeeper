# SiteKeeper API 接口文档

版本：1.3（2026-12-08，新增 GET/PUT /api/v1/config 配置文件读写）

SiteKeeper 内置 HTTP/SSE 服务，供平台、HMI、第三方系统直连，用于：

- 读取全部点位实时值（拉取或订阅推送）
- 读取 DO/DI 通道定义（现场接线设备名称随站点配置）
- 读取报警规则配置（条件/联动随站点配置）
- 下载/上传配置文件（校验后保存，重启生效）
- 执行 DO 控制指令（同步回执，带幂等保护）
- 订阅告警事件（等级变化实时推送）

与 `docs/MQTT控制指令设计.md`（设计基线，已冻结）的关系：本文档描述**实际实现**的接口形态，字段与行为以本文档为准。

---

## 1. 通用约定

| 项目 | 约定 |
|---|---|
| 监听地址 | `0.0.0.0:<port>`，默认端口 9100（配置根节 `api.port`） |
| 传输 | 明文 HTTP（非 TLS），JSON 编码 UTF-8 |
| 时间戳 | 均为 epoch 毫秒（int64）。点位 `ts` 为采集/计算时间；回执 `Timestamp` 为服务端生成回执时刻 |
| 数值 | `value` 为变换后的工程值；`raw` 为寄存器原始值 |
| 质量 | `quality` 取 `"Good"` / `"Timeout"` / `"Bad"` 三值；无数据点位 `value=0, quality="Bad", ts=0` |
| 错误体 | 非 2xx 响应统一为 `{"Status":"error","Message":"<原因>"}` |

### 1.1 认证（可选）

配置 `api.token` 非空时启用，所有端点（含 SSE）必须携带令牌，否则返回 401：

- 请求头：`Authorization: Bearer <token>`
- 或查询参数：`?token=<token>`（浏览器 EventSource 无法设置请求头时使用）

`api.token` 为空（默认）时免认证。

### 1.2 配置项（`api` 根节，存在即启用）

```json
{ "api": { "port": 9100, "token": "", "stream_interval_ms": 1000, "max_clients": 2 } }
```

| 字段 | 默认 | 说明 |
|---|---|---|
| `port` | 9100 | 监听端口（1~65535） |
| `token` | "" | 空 = 免认证 |
| `stream_interval_ms` | 1000 | SSE 快照推送周期，最小 200 |
| `max_clients` | 2 | SSE 最大并发连接数（1~64），超出返回 503；受线程池上限约束，实际并发不超过 3（4 线程中始终留 1 路给 REST） |

---

## 2. GET /api/v1/hello — 服务信息

```json
{
  "Service": "sitekeeper",
  "Version": "1.0.0",
  "Ports": 2,
  "Points": 18,
  "Control": true,
  "Timestamp": 1796663304096
}
```

| 字段 | 类型 | 说明 |
|---|---|---|
| Ports | int | 采集端口数 |
| Points | int | 点位数（含计算公式点） |
| Control | bool | 控制回路是否运行中 |

用途：连通性/版本探测。通道名等静态信息见 `/api/v1/control`。

---

## 3. GET /api/v1/control — 控制通道定义

现场各站点 DO/DI 接线设备不同，通道名称随站点配置，网关运行时对外提供。平台/HMI/第三方不得硬编码名称。

```json
{
  "model": "ZQWL-IO-CN1R4",
  "timestamp": 1796663304096,
  "do": [
    { "do_no": 0, "name": "ac1", "label": "空调1", "power_on": "last",
      "nc": false, "confirm": { "di": 1, "status": "on" },
      "status": { "1": "运行", "0": "停止" } },
    { "do_no": 2, "name": "fan", "label": "排气扇", "power_on": "off",
      "nc": false,
      "status": { "1": "运行", "0": "停止" } }
  ],
  "di": [
    { "di_no": 4, "name": "door_magnet", "label": "门磁",
      "status": { "1": "开门", "0": "关门" } }
  ]
}
```

| 字段 | 说明 |
|---|---|
| model | 模块型号；空串 = 默认 8 路设备；`ZQWL-IO-CN1R4` = 4 路 |
| do[] / di[] | 仅列出配置中定义过的通道；`do_no`/`di_no` 即路号索引（0 起） |
| name / label | 英文标识 / 中文显示名（label 可空，显示时回退 name） |
| status | DO/DI 通道状态显示文本（`"1"` = 值 1，`"0"` = 值 0；可空，显示回退 1/0） |
| power_on | 该路上电恢复策略（逻辑语义）：`off`（默认设备关）/ `on`（设备开）/ `last`（恢复断电前逻辑状态，网关落盘记忆） |
| nc | 常闭接线；`true` = 逻辑开对应线圈断开，物理线圈值 = 逻辑值 XOR `nc`（ControlLoop 自动换算）；缺省 `false` |
| confirm | 反馈确认：`di` 为反馈路号，`status` 为**设备逻辑开时**的 DI 期望（`on` = 值 1 / `off` = 值 0）；未配置反馈时无此字段 |

无 `control` 配置节时返回 `{"model":"","do":[],"di":[],...}`（200）。控制未运行时本接口**仍可查询**（元数据与运行状态无关）。

---

## 4. GET /api/v1/alarm — 报警规则配置

报警规则随站点配置（`modbus_config.json` 根级 `alarm` 数组），网关运行时对外提供。平台/HMI/第三方据此展示报警清单与条件，事件推送见 `/api/v1/stream` 的 `event: alarm`。

```json
{
  "count": 2,
  "rules": [
    {
      "code": 1001,
      "name": "temp_high",
      "label": "库温过高",
      "enable": true,
      "delay": 10,
      "tag": "ambient_temp",
      "condition": { "type": "limit", "max": 30.0 },
      "linkage": { "do_no": 1, "target": true, "restore": true }
    },
    {
      "code": 1002,
      "name": "door_open",
      "label": "门磁",
      "enable": true,
      "delay": 0,
      "tag": "door_magnet.state",
      "condition": { "type": "status", "value": 0 }
    }
  ],
  "timestamp": 1796663304096
}
```

| 字段 | 说明 |
|---|---|
| count | 规则条数 |
| rules[] | 按配置顺序列出全部规则 |
| code | 报警码（上位机识别报警内容，1..999999 全局唯一） |
| name / label | 规则英文标识 / 中文显示名（label 未配置时回退 name） |
| enable | 规则是否启用（停用规则不参与评测，但仍列出） |
| delay | 延时确认秒数（0~600，默认 5）；`0` = 立即报警，条件持续满足满该时长才报警，恢复立即 |
| tag | 监控点位全名（与 snap `points[].name` 对应；位点位为 `reg.bit` 形式，计算点亦可） |
| condition.type | `"limit"`：数值阈值；`"status"`：位点位电平 |
| condition.max / min | limit 条件二选一：`max` = value 大于该值报高；`min` = value 小于该值报低 |
| condition.value | status 条件：报警电平 0/1（位等于该值时报警） |
| linkage | 可选，仅配置联动时出现：`do_no` 动作 DO 路号，`target` 触发写入值，`restore` 恢复复位值 |

无 `alarm` 配置时返回 `{"count":0,"rules":[],"timestamp":...}`（200）。

---

## 5. GET /api/v1/config — 下载配置文件

返回网关正在使用的配置文件原文（`modbus_config.json`，body 即 JSON 文本本身，无包装对象），供 ConfigTool 等工具编辑 / 备份。

- 响应 `Content-Type: application/json; charset=utf-8`
- 读取失败（文件缺失 / 无权限）返回 500 `{"Status":"error","Message":"read config failed"}`

---

## 6. PUT /api/v1/config — 上传配置文件

body 为配置文件原文（上限 1 MiB）。网关先写入临时文件并完整校验（JSON 解析 + 配置校验 + 点表编译），通过后原文件备份为 `.bak` 并替换；**重启后生效**，与 console `put config` 语义一致。校验失败保留原文件不动。

成功（HTTP 200）：

```json
{ "Status": "saved", "Bytes": 4831, "Message": "restart to apply" }
```

| 码 | 场景 |
|---|---|
| 400 | body 为空 / 超过 1 MiB / 配置校验失败（Message 为具体原因） |
| 500 | 临时文件写入或替换失败 |

---

## 7. GET /api/v1/snap — 快照（拉取）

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
| seq | API 帧序号（服务端每次生成自增），用于判断帧新旧 |
| ts | 本帧生成时刻（root 级） |
| points[] / computed[] | 采集点 / 边缘计算点；`id` 为点位编号，`ts` 为采集时间 |
| control | 控制未运行时为 `null` |
| control.di_mask / do_mask | 8 路位图（bit0 = 0 路）；`do_mask` 为逻辑位图（已按 nc 换算） |
| control.di[] / do[] | 固定 8 项（逻辑路数），`value` 为 0/1（DO 为设备逻辑值，另附 `raw` 物理线圈原值）；已配置通道附带 `name`/`label`；DO 另有 `override_until`（人工优先窗口到期毫秒时间戳，0 = 无窗口） |

`ZQWL-IO-CN1R4` 物理只有 4 路，高 4 路恒为 0。

---

## 8. GET /api/v1/sysinfo — 系统资源

网关自身的资源快照（CPU 占用需约 200ms 采样窗口，响应约有 0.2s 延迟；建议客户端轮询间隔 ≥1s）。

```json
{
  "timestamp": 1733702400000,
  "uptime_s": 93784,
  "cpu": { "percent": 23.4, "cores": [21.0, 25.8] },
  "mem": { "total_kb": 124192, "avail_kb": 82016, "percent": 34.0 },
  "disk": { "path": "/overlay", "total_kb": 51200, "free_kb": 38604, "percent": 24.6 },
  "load": [0.35, 0.2, 0.15],
  "procs": 42
}
```

| 字段 | 说明 |
|---|---|
| timestamp | 响应时刻（epoch ms） |
| uptime_s | 系统运行时长（秒） |
| cpu.percent | 总体 CPU 占用率（%） |
| cpu.cores[] | 每核占用率（%）；Windows 下为空数组 |
| mem.total_kb / avail_kb / percent | 物理内存总量 / 可用 / 占用率 |
| disk.path | 统计挂载点：OpenWrt 为 `/overlay`（失败回退 `/`），Windows 为 exe 所在盘 |
| disk.total_kb / free_kb / percent | 磁盘总量 / 可用 / 占用率 |
| load[3] | 1/5/15 分钟负载（Windows 下为 0） |
| procs | 进程/线程总数（取自 /proc/loadavg）；Windows 下不返回该字段 |

读取失败返回 500，错误体 `{"Status":"error","Message":"sys read failed: ..."}`。

---

## 9. GET /api/v1/stream — SSE 实时推送

响应：`Content-Type: text/event-stream; charset=utf-8`，服务端主动推送，单连接可同时接收快照与告警。

### 9.1 事件类型

**`event: snap`** — 快照帧，字段与 `/api/v1/snap` 完全相同。

- 连接建立后立即发送首帧（含补发的历史报警，报警先于快照）
- 之后按 `stream_interval_ms` 周期推送

**`event: alarm`** — 告警等级变化（事件驱动，仅变化时推送）：

```json
{ "code": 1001, "rule": "temp_high", "rule_label": "温度过高开排气扇",
  "tag_id": 0, "name": "temperature", "label": "温度",
  "level": "high", "value": 700000.0, "ts": 1796662572544 }
```

| 字段 | 说明 |
|---|---|
| code | 报警码（配置 `alarm[].code`，上位机识别报警内容） |
| rule / rule_label | 告警规则英文名 / 中文显示名（配置 `alarm[].name` / `label`） |
| tag_id | 点位 id（与 snap points[].id 对应） |
| name / label | 点位全名 / 中文显示名（计算点亦可） |
| level | `"high"`（报高）/ `"low"`（报低）/ `"restore"`（恢复） |
| value / ts | 触发值及其采集时间 |

- 报警环形队列保留最近 **64 条**：新连接建立时先补发队列内历史报警，再推实时
- 服务端空闲 15 秒发送注释帧 `: ping`（客户端应忽略）

### 9.2 示例报文

```
event: alarm
data: {"code":1001,"rule":"temp_high","rule_label":"温度过高开排气扇","tag_id":0,"name":"temperature","label":"温度","level":"high","value":700000.0,"ts":1796662572544}

event: snap
data: {"seq":43,"ts":1796663304096,"points":[...],"computed":[...],"control":{...}}

```

### 9.3 连接管理

- 并发上限 `max_clients`（且不超过线程池-1 = 3），超出返回 503（错误体 `stream clients limit`）
- 客户端断开后服务端自动清理；断线重连会丢失中间快照帧，报警可经环形队列补发（最多 64 条）
- EventSource 场景用 `?token=<token>` 认证

---

## 10. POST /api/v1/control — 控制指令

### 10.1 请求

```json
{ "cmd_id": "6f1c2ab34d5e4f009a1b2c3d4e5f6789", "do": 2, "power": "on" }
```

| 字段 | 必填 | 说明 |
|---|---|---|
| cmd_id | 是 | 发送方生成的幂等键（≤64 字符，推荐 UUID），原样带回 |
| do | 是 | DO 路号 0~7 |
| power | 是 | `"on"` = 设备开 / `"off"` = 设备关（继电器实际动作受通道 `nc` 配置影响） |

### 10.2 成功回执（HTTP 200）

```json
{
  "CommandId": "6f1c2ab34d5e4f009a1b2c3d4e5f6789",
  "Status": "done",
  "Message": "ok",
  "Result": { "do": 2, "power": "on", "actual_di": 1 },
  "Timestamp": 1796662587496
}
```

- `Status`：`"done"` / `"error"`
- `Result.actual_di`：仅配置了反馈 DI 的通道才出现
- 执行失败（写失败/反馈超时等）HTTP 仍为 200，`Status="error"`，`Message` 见下表

### 10.3 Message 错误文案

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

### 10.4 幂等语义

- 缓存最近 **64 条**回执，TTL **10 分钟**
- 同 `cmd_id` 同参数重发：直接返回缓存回执（`Timestamp` 不变），不重复执行
- 同 `cmd_id` 不同参数：409 `id conflict`
- 无反馈 DI 的通道指令毫秒级完成，`device busy` 很难触发（并发窗口极窄）

### 10.5 人工优先窗口

- HTTP 控制指令（`POST /api/v1/control`）视为人工命令（`request.manual=true`）：写成功后该路 DO 开启人工优先窗口（时长 `control.manual_override_ms`，默认 10 分钟，0 = 关闭）
- 窗口内报警联动对该路 DO 的动作与恢复都会被跳过；窗口到期或 console `ctl release do=N` 后联动立即恢复纠偏
- 当前窗口可从 `/api/v1/snap` 的 `control.do[].override_until` 查看

---

## 11. GET /api/v1/ctl/{cmd_id} — 查询回执

返回该 `cmd_id` 的缓存回执（HTTP 200，格式同 10.2）；不存在或已过期返回 404：

```json
{ "Status": "error", "Message": "not found" }
```

---

## 12. HTTP 状态码汇总

| 码 | 场景 |
|---|---|
| 200 | 成功；控制执行失败（Status=error）也走 200 |
| 400 | 请求体 JSON 非法 / 字段缺失 / 路号或取值越界 |
| 401 | 令牌缺失或错误 |
| 404 | 回执缓存未命中 |
| 409 | id conflict / device busy |
| 500 | config 读写失败 / sys 采集失败 |
| 503 | 控制未运行（control）/ SSE 并发超限（stream） |

---

## 13. curl 示例

```bash
# 服务信息
curl http://192.168.1.157:9100/api/v1/hello

# 控制通道定义
curl http://192.168.1.157:9100/api/v1/control

# 报警规则配置
curl http://192.168.1.157:9100/api/v1/alarm

# 下载配置文件
curl http://192.168.1.157:9100/api/v1/config -o modbus_config.json

# 上传配置文件（校验通过后保存，重启生效）
curl -X PUT http://192.168.1.157:9100/api/v1/config \
     -H "Content-Type: application/json" \
     --data-binary @modbus_config.json

# 快照
curl http://192.168.1.157:9100/api/v1/snap

# 系统资源
curl http://192.168.1.157:9100/api/v1/sysinfo

# 订阅推送（Ctrl+C 结束）
curl -N http://192.168.1.157:9100/api/v1/stream

# 开 DO2（设备开）
curl -X POST http://192.168.1.157:9100/api/v1/control \
     -H "Content-Type: application/json" \
     -d '{"cmd_id":"test-001","do":2,"power":"on"}'

# 查询回执
curl http://192.168.1.157:9100/api/v1/ctl/test-001

# 启用 token 时（SSE 用查询参数）
curl -N "http://192.168.1.157:9100/api/v1/stream?token=sk-xxxx"
curl -H "Authorization: Bearer sk-xxxx" http://192.168.1.157:9100/api/v1/snap
```
