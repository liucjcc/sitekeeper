# 动环网关设备控制指令设计（兼容平台）

> 参照平台链路：PlatformManager → DataPlatform（SignalR + Redis）→ RGMqttClientService（MQTT）→ 设备。
> 本文定义 sitekeeper 作为被控设备接入平台时的指令协议。

## 1. 设计原则

- 完全对齐平台现有协议：信封 `{id, cmd, params}`、MQTT 主题、字段大小写、状态词表。
- 设备侧只产生三种状态：`ack` / `done` / `error`；`accepted`、`sent` 由平台生成。
- console、未来 HTTP、MQTT 共用同一控制内核与状态机，MQTT 只做协议适配。

## 2. MQTT 主题与消息流

| 方向 | 主题 | 说明 |
|---|---|---|
| 下行 | `{root}/{owner}/{catalog}/{deviceId}/down` | 不含功能段，功能在内层 `cmd` 字段 |
| 上行 | `.../up/ack` | 受理回执 |
| 上行 | `.../up/response` | 执行结果（兼容 `cmdres`） |
| 上行 | `.../up/data` | 实时数据（离线判定依赖，周期 5~10s < 平台 120s） |

QoS1；root 默认 `qdrgdz`。

## 3. 下行指令格式

外层（平台 RGMqttClientService 发布，网关先反序列化外层、再解析 `payload` 字符串）：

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

内层支持两种 `cmd`：

1. **`modbus_command`（平台标准，必做）**
   `params`: `[{name, address, type, value, op, bo, autoreset}]`
   - `op:"w"`：按地址映射写 DO；`autoreset:true` 视为脉冲（写值→DI 确认→自动回 0）；
   - `op:"r"`：返回映射点的当前值列表。
2. **`ctl`（网关简版，HMI/第三方直连用）**
   `params`: `[{"do":3,"value":1}]` 或 `{"do":3,"value":1}`。

地址映射放在网关配置的设备模板中：

```json
"mqtt": { "ctl_map": [
  { "address": 7217, "do": 0, "pulse": true, "on_value": 1 }
]}
```

未映射地址直接回 `error`（不落总线）。

## 4. 上行回执（字段 PascalCase，匹配平台解析器）

**ack**（解析、查重、占锁通过后立即发，先于执行）：

```json
{"CommandId":"...","DeviceId":"sk-001","Status":"ack","Result":"accepted","Timestamp":1733...}
```

**response**：

```json
{"CommandId":"...","DeviceId":"sk-001","Status":"done","Message":"ok",
 "Result":[{"name":"do0","address":7217,"type":"UINT16","value":1,"op":"w"}],"Timestamp":...}
```

失败：`Status:"error"`，`Message` 取 `"device busy"` / `"invalid param"` / `"write failed"` / `"do readback failed"` / `"di read failed"` / `"execution timeout"`。
`Result` 超过 8KB 不发（平台会丢弃并告警）。

## 5. 执行与可靠性规则

- 流程：解析校验 → 幂等查重 → DO 忙锁 → 立即 `ack` → 写 → DO 回读校验 → DI 回读确认（默认 2s，可配）→ `done`；任一步失败 → `error`。
- 设备侧执行超时默认 5s，必须显著小于平台 60s 指令超时与 UI 120s 等待上限。
- 幂等：缓存最近 64 条 `commandId` 的结果（TTL 10 分钟），重复下发只重发缓存回执，不重复执行。
- 忙锁：单个 DO 同时只允许一条指令，忙则 `error "device busy"`；与平台设备锁形成双保险。
- `commandId` 一律取内层 `id`（与外层 `commandId` 相同），回执原样带回。

### commandId 规则（发送方自定义）

- 由发送方生成（推荐 UUID，长度 ≤64），接收方不校验格式，只做查重并在回执中原样带回（ack / done / error、HTTP 响应、SSE 事件一致）。
- 作为幂等键：同 id 重复下发（网络重试）→ 返回缓存结果，不重复执行；同 id 但 params 不同 → `error "id conflict"`。
- 缓存按客户端（token/连接）隔离，或强制 UUID 格式避免跨客户端撞号；保留最近 64 条、TTL 10 分钟。
- 第三方/HTTP 必填（否则重试无法去重）；HMI 可省略，由服务端生成并在响应中返回（该次调用无幂等保护）。
- MQTT 平台路径即平台生成 GUID，语义与上述一致，无需特殊处理。

## 6. 与现有 console / 未来 HTTP 的关系

- console `ctl do=n value=v`、`POST /api/v1/control {"cmd_id","do","power"}`（power 取 on/off，内部映射 value 1/0）、MQTT 下行，统一映射为内部任务 `ControlJob{cmdId, do, value, pulse}`，走同一执行器和状态机。
- 各入口的 value/power 均为**设备逻辑语义**；`nc` 物理换算只在 ControlLoop 执行。
- 人工优先窗口（`manual_override_ms`）：console / HTTP（HMI、ConfigTool）均属人工命令，写成功即开窗；MQTT 为平台自动通道，`manual=false`，不开窗（2026-12-09 决策）。
- `pulse`（点动）暂缓：现场控制设备均为保持型，P0-4 不做（2026-12-08 决定）；MQTT 接入若遇平台 `autoreset` 需求再实现。
- `cmd_id` 来源：console 自动生成、HTTP 由客户端传入、MQTT 用平台 `commandId`。
- 动环数据/历史仍走 `up/data`、`up/history`，与控制链路解耦。

## 7. 平台侧配置要点

- 平台设备目录（catalog）建网关模板：Catalog=SKGW；动作命令按 `modbus_command` 写触发寄存器，由 `ctl_map` 映射到 DO。
- 平台 OFFLINE_TIMEOUT=120s，网关 `up/data` 周期建议 5~10s。
- 平台设备锁 + 网关 DO 忙锁双保险；网关执行超时（5s）< 平台指令超时（60s）< UI 等待（120s）。
