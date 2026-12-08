#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "alarm/AlarmEvaluator.h"
#include "app/AppConfig.h"
#include "control/ControlTypes.h"
#include "snap/PointValue.h"
#include "tag/ModbusConfig.h"
#include "tag/TagCompiler.h"

class ControlLoop;

namespace httplib {
class Server;
struct Request;
struct Response;
class DataSink;
}

// HTTP/SSE API 服务：第三方/平台直连接口（cpp-httplib，单头、C++11、非 TLS）。
// 控制语义与 console ctl 一致（同一 ControlLoop::execute 执行器），
// 回执格式对齐平台协议（PascalCase，见 docs/MQTT控制指令设计.md）。
//
// 端点（token 非空时需 Authorization: Bearer <token> 或 ?token=<token>，否则 401）：
//   GET  /api/v1/hello        服务信息
//   GET  /api/v1/control      控制通道定义（DO/DI 路号 + name/label，随站点配置），
//                             平台/HMI/第三方据此显示现场实际接线设备
//   GET  /api/v1/alarm        报警规则配置（code/name/label/enable/tag/condition/linkage）
//   GET  /api/v1/config       配置文件原文（JSON 文本）
//   PUT  /api/v1/config       上传配置文件（body 为原文）：校验通过后备份 .bak 并替换，
//                             重启后生效（语义同 console put config）
//   GET  /api/v1/snap         全部点位最新值 + DO/DI 状态（JSON；控制块内通道带 name/label）
//   GET  /api/v1/sysinfo      系统资源快照（CPU/内存/磁盘/负载/运行时长，JSON；
//                             CPU 占用需约 200ms 采样窗口）
//   GET  /api/v1/stream       SSE 流：event: snap（连接即发 + 周期推送），
//                             event: alarm（告警等级变化实时推送；新连接先补发最近 64 条）；
//                             15s 无数据发 ": ping" 注释帧；并发数受 max_clients 限制
//   POST /api/v1/control      body {"cmd_id","do","power"}：power 取 "on"/"off"，
//                             同步执行后回 done/error 回执；
//                             cmd_id 必填（作幂等键：最近 64 条 / TTL 10 分钟，
//                             同 id 同参数直接重发缓存回执，同 id 不同参数回 id conflict）
//   GET  /api/v1/ctl/{cmd_id} 查询缓存回执（无则 404）
//
// 线程模型：请求在 httplib 线程池（上限 4 线程）内执行；ctl 用 ctl_mtx_ try_lock
// 做忙锁（忙则 device busy，不排队），execute() 最长阻塞 confirm_timeout_ms。
// SSE 每连接占用一个池线程，provider 等待广播线程发布的共享快照（mutex + 版本号）。
class ApiServer
{
public:
    using ValuesSource = std::function<std::vector<PointValue>()>;
    using Executor     = std::function<ControlResult(const ControlRequest&)>;

    /**
     * @brief 构造（空实现；置于 cpp 中以保证 httplib::Server 前向声明可用）。
     */
    ApiServer();

    /**
     * @brief 析构：先 stop() 关闭全部连接再销毁。
     */
    ~ApiServer();

    ApiServer(const ApiServer&) = delete;
    ApiServer& operator=(const ApiServer&) = delete;

    /**
     * @brief 绑定端口并启动 HTTP/SSE 服务（监听线程 + 快照广播线程）。
     * @param[in]  api_config api 节配置（端口/令牌/推送周期/并发上限）。
     * @param[in]  tags       编译点表，生命周期须长于本对象。
     * @param[in]  config     原始配置（hello 概要用），生命周期须长于本对象。
     * @param[in]  values     快照值提供者（通常包 SnapshotStore::all）。
     * @param[in]  executor   控制执行器；为空时 ctl 回 control not running。
     * @param[in]  control    控制回路（取 DO/DI 状态；未运行时传 nullptr）。
     * @param[in]  config_path 配置文件路径（GET/PUT /api/v1/config 用）。
     * @param[out] error      失败原因（端口被占用等）。
     * @return 成功返回 true。
     */
    bool start(const ApiConfig& api_config, const CompiledTags& tags,
               const ModbusConfig& config, ValuesSource values, Executor executor,
               const ControlLoop* control, const std::string& config_path,
               std::string& error);

    /**
     * @brief 停止监听、唤醒并断开全部 SSE 连接（可重复调用）。
     */
    void stop();

    /**
     * @brief 推送一条告警事件（线程安全）。
     *
     * 可在 start() 之前调用：事件只进环形队列，SSE 客户端连接后补发。
     * @param[in] state 告警等级变化（AlarmService 事件回调）。
     */
    void push_alarm(const AlarmState& state);

private:
    /**
     * @brief 注册路由与 token 预检。
     */
    void setup_routes();

    /**
     * @brief 校验请求令牌；token 为空时一律放行。
     * @param[in] req 当前请求。
     * @return 通过返回 true。
     */
    bool authorized(const httplib::Request& req) const;

    /**
     * @brief POST /api/v1/control：解析、幂等查重、忙锁、同步执行并回执。
     * @param[in]  req 请求（body 为 {"cmd_id","do","power"}，power 取 "on"/"off"）。
     * @param[out] res 响应（done/error 回执或错误体）。
     */
    void handle_control_post(const httplib::Request& req, httplib::Response& res);

    /**
     * @brief GET /api/v1/contrl/{cmd_id}：返回缓存回执，未命中 404。
     * @param[in]  req 请求（matches[1] = cmd_id）。
     * @param[out] res 响应。
     */
    void handle_control_query(const httplib::Request& req, httplib::Response& res);

    /**
     * @brief GET /api/v1/config：返回配置文件原文。
     * @param[out] res 响应（原文 JSON 文本或错误体）。
     */
    void handle_config_get(httplib::Response& res);

    /**
     * @brief PUT /api/v1/config：校验（load_config + compile_tags）后备份替换。
     * @param[in]  req 请求（body 为配置原文，上限 1MiB）。
     * @param[out] res 响应（saved 回执或错误体）。
     */
    void handle_config_put(const httplib::Request& req, httplib::Response& res);

    /**
     * @brief 生成快照 JSON（seq/ts/points/computed/control）。
     *
     * seq 为 API 帧序号（每次生成自增）；root ts 为生成时刻；
     * 点位 ts 为采集时间。无数据点位 value/raw=0、quality=Bad、ts=0。
     * control 块内 do[]/di[] 项对已配置通道附带 name/label。
     *
     * @return JSON 文本。
     */
    std::string build_snap_json() const;

    /**
     * @brief 生成控制通道定义 JSON（model/do[]/di[]，字段 do_no/di_no + name/label）。
     * @return JSON 文本。
     */
    std::string build_control_json() const;

    /**
     * @brief 生成报警规则配置 JSON（count/rules[]；condition 按 limit(max|min)/status 输出，
     *        配置了联动时附带 linkage{do_no,target,restore}）。
     * @return JSON 文本。
     */
    std::string build_alarm_json() const;

    /**
     * @brief 广播线程：按 interval_ms 周期重建共享快照并唤醒 SSE 连接。
     * @param[in] interval_ms 推送周期（毫秒）。
     */
    void broadcast_loop(int interval_ms);

    /**
     * @brief SSE 内容提供者：发首帧后等待新版本，超时发 ping；返回 false 断开。
     * @param[in] sink 分块输出。
     * @return 正常应返回 false（连接结束）。
     */
    bool stream_pump(httplib::DataSink& sink);

    /**
     * @brief 幂等回执缓存：清理过期条目（调用方须持 cache_mtx_）。
     * @param[in] now 当前 epoch 毫秒。
     */
    void purge_cache(int64_t now);

    ApiConfig api_config_;
    const CompiledTags* tags_ = nullptr;
    const ModbusConfig* config_ = nullptr;
    ValuesSource values_;
    Executor executor_;
    const ControlLoop* control_ = nullptr;
    std::string config_path_;

    std::unique_ptr<httplib::Server> server_;
    std::thread listen_thread_;
    std::atomic_bool stop_{false};
    bool running_ = false;

    std::thread broadcast_thread_;
    mutable std::mutex snap_mtx_;
    std::condition_variable snap_cv_;
    std::string snap_json_;
    uint64_t snap_version_ = 0;
    mutable std::atomic<uint64_t> api_frame_seq_{0};

    std::deque<std::pair<uint64_t, AlarmState>> alarm_events_;  // 最近报警（持 snap_mtx_）
    uint64_t alarm_seq_ = 0;                                    // 报警序号（同上）

    std::atomic<int> stream_clients_{0};

    std::mutex ctl_mtx_;                 // try_lock 忙锁：同时只执行一条指令

    struct CacheEntry {
        std::string signature;           // 参数签名（do/value），用于 id conflict 判定
        std::string response;            // 完整回执 JSON 文本
        int64_t     ts_ms = 0;           // 写入时刻（TTL 判定）
    };
    mutable std::mutex cache_mtx_;
    std::map<std::string, CacheEntry> cache_;   // key = cmd_id
};
