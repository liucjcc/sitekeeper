#include "api/ApiServer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "cpp-httplib/httplib.h"

#include "control/ControlLoop.h"
#include "sys/SysMonitor.h"

using json = nlohmann::json;

namespace {

const std::size_t kCacheLimit = 64;                       // 幂等缓存条数上限
const int64_t     kCacheTtlMs = 10 * 60 * 1000;           // 缓存 TTL：10 分钟
const int         kPingIntervalMs = 15000;                // SSE 空闲 ping 周期
const std::size_t kThreadPoolMax = 4;                     // 线程池上限（HMI + 第三方 PC 场景足够）
const std::size_t kRestHeadroom = 2;                      // 池 = min(max_clients + 2, 4)；SSE 每连接占一槽

double round1(double value) { return std::round(value * 10.0) / 10.0; }
const std::size_t kAlarmKeep = 64;                        // 报警环形队列保留条数
const std::size_t kMaxConfigBytes = 1048576;              // 配置文件上限：1 MiB

int64_t epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

const char* quality_text(Quality quality) {
    switch (quality) {
    case Quality::Good:    return "Good";
    case Quality::Timeout: return "Timeout";
    case Quality::Bad:     return "Bad";
    }
    return "Bad";
}

// 控制错误码 → 平台错误文案（docs/MQTT控制指令设计.md §4）
const char* control_error_text(ControlError err) {
    switch (err) {
    case ControlError::None:           return "ok";
    case ControlError::NotRunning:     return "control not running";
    case ControlError::NoChannel:      return "invalid param";
    case ControlError::DoWriteFailed:  return "write failed";
    case ControlError::DoReadbackFailed: return "do readback failed";
    case ControlError::DiReadFailed:   return "di read failed";
    case ControlError::ConfirmTimeout: return "execution timeout";
    }
    return "unknown error";
}

const BitConfig* find_bit(const RegisterConfig& reg, int bit_index) {
    for (const auto& bit : reg.bits) {
        if (bit.bit == bit_index) return &bit;
    }
    return nullptr;
}

// 点位英文名：寄存器 name，位点再加 ".<位 name>"（与 console / AppManager 一致）。
std::string tag_name(const TagDef& tag) {
    const RegisterConfig& reg = *tag.reg;
    if (tag.bit_index >= 0) {
        const BitConfig* bit = find_bit(reg, tag.bit_index);
        const std::string part = (bit && !bit->name.empty())
                                     ? bit->name
                                     : "#" + std::to_string(tag.bit_index);
        return reg.name + "." + part;
    }
    return reg.name;
}

std::string tag_label(const TagDef& tag) {
    const RegisterConfig& reg = *tag.reg;
    if (tag.bit_index >= 0) {
        const BitConfig* bit = find_bit(reg, tag.bit_index);
        const std::string part = bit ? display_name(*bit)
                                     : "#" + std::to_string(tag.bit_index);
        return display_name(reg) + "." + part;
    }
    return display_name(reg);
}

void set_json(httplib::Response& res, const json& body, int status = 200) {
    res.status = status;
    res.set_content(body.dump(), "application/json; charset=utf-8");
}

json error_body(const std::string& message) {
    json body;
    body["Status"] = "error";
    body["Message"] = message;
    return body;
}

json point_json(uint32_t id, const std::string& name, const std::string& label,
                const PointValue* value, const std::string& unit) {
    json point;
    point["id"] = id;
    point["name"] = name;
    point["label"] = label;
    point["value"] = value != nullptr ? value->value : 0.0;
    point["raw"] = value != nullptr ? value->raw : 0.0;
    point["quality"] = value != nullptr ? quality_text(value->quality) : "Bad";
    point["unit"] = unit;
    point["ts"] = value != nullptr ? value->ts_ms : 0;
    return point;
}

// 报警事件 JSON：code 为报警码（上位机识别），rule 为规则名（同一 tag 多规则时区分），
// level 取 high/low/restore（恢复），ts 为触发值的采集时间；name/label 为监控点位（含计算点）。
std::string alarm_json(const CompiledTags& tags, const ModbusConfig& config,
                       const AlarmState& state) {
    json ev;
    const std::vector<AlarmRuleConfig>& rules = config.alarm_rules();
    if (state.rule_index < rules.size()) {
        ev["code"] = rules[state.rule_index].code;
        ev["rule"] = rules[state.rule_index].name;
        ev["rule_label"] = display_name(rules[state.rule_index]);
    } else {
        ev["code"] = 0;
        ev["rule"] = "rule" + std::to_string(state.rule_index);
    }
    ev["tag_id"] = state.tag_id;
    ev["name"] = point_name(tags, state.tag_id);
    ev["label"] = point_label(tags, state.tag_id);
    ev["level"] = state.level == AlarmLevel::High
                      ? "high"
                      : (state.level == AlarmLevel::Low ? "low" : "restore");
    ev["value"] = state.value;
    ev["ts"] = state.ts_ms;
    return ev.dump();
}

const DOChannelConfig* find_do_channel(const ControlConfig& control, uint8_t do_no) {
    for (const auto& ch : control.do_channels) {
        if (ch.do_no == do_no) return &ch;
    }
    return nullptr;
}

const DIChannelConfig* find_di_channel(const ControlConfig& control, uint8_t di_no) {
    for (const auto& ch : control.di_channels) {
        if (ch.di_no == di_no) return &ch;
    }
    return nullptr;
}

} // namespace

ApiServer::ApiServer() = default;

ApiServer::~ApiServer() {
    stop();
}

bool ApiServer::start(const ApiConfig& api_config, const CompiledTags& tags,
                      const ModbusConfig& config, ValuesSource values,
                      Executor executor, const ControlLoop* control,
                      const std::string& config_path, std::string& error) {
    error.clear();
    if (running_) {
        error = "api 已在运行";
        return false;
    }

    api_config_ = api_config;
    tags_ = &tags;
    config_ = &config;
    values_ = std::move(values);
    executor_ = std::move(executor);
    control_ = control;
    config_path_ = config_path;

    server_.reset(new httplib::Server());
    const std::size_t pool_size = std::min<std::size_t>(
        static_cast<std::size_t>(api_config_.max_clients) + kRestHeadroom, kThreadPoolMax);
    server_->new_task_queue = [pool_size] { return new httplib::ThreadPool(pool_size); };
    setup_routes();

    if (!server_->bind_to_port("0.0.0.0", api_config_.port)) {
        error = "api: 端口 " + std::to_string(api_config_.port) + " 监听失败";
        server_.reset();
        return false;
    }

    stop_ = false;
    stream_clients_ = 0;
    {
        std::lock_guard<std::mutex> lock(snap_mtx_);
        snap_json_ = build_snap_json();      // 首帧先就绪，SSE 连接即可发送
        snap_version_ = 1;
    }

    running_ = true;
    broadcast_thread_ = std::thread(&ApiServer::broadcast_loop, this,
                                    api_config_.stream_interval_ms);
    listen_thread_ = std::thread([this] {
        if (!server_->listen_after_bind() && !stop_) {
            std::cout << "api: 监听线程退出\n";
        }
    });
    server_->wait_until_ready();         // 确保 stop() 时监听已就绪（避免启动即停止的竞态）
    std::cout << "api: 监听 0.0.0.0:" << api_config_.port
              << "（SSE/HTTP"
              << (api_config_.token.empty() ? "，无认证" : "，token 认证")
              << "，SSE 上限 "
              << std::min<std::size_t>(static_cast<std::size_t>(api_config_.max_clients),
                                       kThreadPoolMax - 1)
              << " 客户端）\n";
    return true;
}

void ApiServer::stop() {
    if (!running_) return;
    stop_ = true;
    snap_cv_.notify_all();               // 唤醒全部 SSE provider
    if (server_) server_->stop();        // 关闭监听并等待连接线程结束
    if (broadcast_thread_.joinable()) broadcast_thread_.join();
    if (listen_thread_.joinable()) listen_thread_.join();
    server_.reset();
    stream_clients_ = 0;
    running_ = false;
}

void ApiServer::push_alarm(const AlarmState& state) {
    {
        std::lock_guard<std::mutex> lock(snap_mtx_);
        alarm_events_.emplace_back(++alarm_seq_, state);
        while (alarm_events_.size() > kAlarmKeep) alarm_events_.pop_front();
    }
    snap_cv_.notify_all();               // 唤醒 SSE provider 分发
}

void ApiServer::setup_routes() {
    server_->set_pre_routing_handler(
        [this](const httplib::Request& req, httplib::Response& res) {
            if (authorized(req)) return httplib::Server::HandlerResponse::Unhandled;
            set_json(res, error_body("unauthorized"), 401);
            return httplib::Server::HandlerResponse::Handled;
        });

    server_->Get("/api/v1/hello",
                 [this](const httplib::Request&, httplib::Response& res) {
                     json body;
                     body["Service"] = "sitekeeper";
                     body["Version"] = "1.0.0";
                     body["Ports"] = config_ != nullptr ? config_->ports().size() : 0;
                     body["Points"] = tags_ != nullptr ? tags_->total_points() : 0;
                     body["Control"] = control_ != nullptr;
                     body["Timestamp"] = epoch_ms();
                     set_json(res, body);
                 });

    server_->Get("/api/v1/config",
        [this](const httplib::Request&, httplib::Response& res) {
            handle_config_get(res);
        });

    server_->Put("/api/v1/config",
        [this](const httplib::Request& req, httplib::Response& res) {
            handle_config_put(req, res);
        });

    server_->Get("/api/v1/control",
                 [this](const httplib::Request&, httplib::Response& res) {
                     res.set_content(build_control_json(),
                                     "application/json; charset=utf-8");
                 });

    server_->Post("/api/v1/control",
        [this](const httplib::Request& req, httplib::Response& res) {
            handle_control_post(req, res);
        });

    server_->Get("/api/v1/alarm",
                 [this](const httplib::Request&, httplib::Response& res) {
                     res.set_content(build_alarm_json(),
                                     "application/json; charset=utf-8");
                 });

    server_->Get("/api/v1/sysinfo",
                 [this](const httplib::Request&, httplib::Response& res) {
                     SysStatus status;
                     std::string error;
                     if (!read_sys_status(status, error)) {
                         set_json(res, error_body("sys read failed: " + error), 500);
                         return;
                     }
                     json body;
                     body["timestamp"] = epoch_ms();
                     body["uptime_s"] = status.uptime_s;

                     json cpu;
                     cpu["percent"] = round1(status.cpu_percent);
                     cpu["cores"] = json::array();
                     for (double core : status.cores) cpu["cores"].push_back(round1(core));
                     body["cpu"] = cpu;

                     json mem;
                     mem["total_kb"] = status.mem_total_kb;
                     mem["avail_kb"] = status.mem_avail_kb;
                     mem["percent"] = round1(
                         status.mem_total_kb
                             ? (status.mem_total_kb - status.mem_avail_kb) * 100.0 / status.mem_total_kb
                             : 0.0);
                     body["mem"] = mem;

                     json disk;
                     disk["path"] = status.disk_path;
                     disk["total_kb"] = status.disk_total_kb;
                     disk["free_kb"] = status.disk_free_kb;
                     disk["percent"] = round1(
                         status.disk_total_kb
                             ? (status.disk_total_kb - status.disk_free_kb) * 100.0 / status.disk_total_kb
                             : 0.0);
                     body["disk"] = disk;

                     body["load"] = json::array({status.load[0], status.load[1], status.load[2]});
                     if (status.procs >= 0) body["procs"] = status.procs;
                     set_json(res, body);
                 });

    server_->Get("/api/v1/snap",
                 [this](const httplib::Request&, httplib::Response& res) {
                     res.set_content(build_snap_json(),
                                     "application/json; charset=utf-8");
                 });

    server_->Get("/api/v1/stream",
                 [this](const httplib::Request&, httplib::Response& res) {
                     // SSE 上限不超过池大小-1，确保至少一路线程随时处理 REST
                     const std::size_t limit = std::min<std::size_t>(
                         static_cast<std::size_t>(api_config_.max_clients), kThreadPoolMax - 1);
                     if (stream_clients_.fetch_add(1) >= limit) {
                         stream_clients_.fetch_sub(1);
                         set_json(res, error_body("stream clients limit"), 503);
                         return;
                     }
                     res.status = 200;
                     res.set_header("Cache-Control", "no-cache");
                     res.set_header("X-Accel-Buffering", "no");
                     res.set_chunked_content_provider(
                         "text/event-stream; charset=utf-8",
                         [this](std::size_t, httplib::DataSink& sink) {
                             return stream_pump(sink);
                         },
                         [this](bool) { stream_clients_.fetch_sub(1); });
                 });



    server_->Get(R"(/api/v1/ctl/([^/]+))",
                 [this](const httplib::Request& req, httplib::Response& res) {
                     handle_control_query(req, res);
                 });
}

bool ApiServer::authorized(const httplib::Request& req) const {
    if (api_config_.token.empty()) return true;
    const std::string auth = req.get_header_value("Authorization");
    if (auth == "Bearer " + api_config_.token) return true;
    return req.get_param_value("token") == api_config_.token;
}

void ApiServer::handle_config_get(httplib::Response& res) {
    if (config_path_.empty()) {
        set_json(res, error_body("config path not set"), 500);
        return;
    }
    std::ifstream in(config_path_.c_str(), std::ios::binary);
    if (!in) {
        set_json(res, error_body("read config failed"), 500);
        return;
    }
    std::ostringstream text;
    text << in.rdbuf();
    if (in.bad()) {
        set_json(res, error_body("read config failed"), 500);
        return;
    }
    res.set_content(text.str(), "application/json; charset=utf-8");
}

void ApiServer::handle_config_put(const httplib::Request& req, httplib::Response& res) {
    if (config_path_.empty()) {
        set_json(res, error_body("config path not set"), 500);
        return;
    }
    if (req.body.empty()) {
        set_json(res, error_body("config body empty"), 400);
        return;
    }
    if (req.body.size() > kMaxConfigBytes) {
        set_json(res, error_body("config too large"), 400);
        return;
    }

    const std::string tmp_path = config_path_ + ".new";
    {
        std::ofstream out(tmp_path.c_str(), std::ios::binary | std::ios::trunc);
        if (!out) {
            set_json(res, error_body("write config failed"), 500);
            return;
        }
        out.write(req.body.data(), static_cast<std::streamsize>(req.body.size()));
        out.close();
        if (!out) {
            std::remove(tmp_path.c_str());
            set_json(res, error_body("write config failed"), 500);
            return;
        }
    }

    // 先校验再替换：校验失败保留原文件不动
    ModbusConfig uploaded;
    std::string err;
    if (!uploaded.load_config(tmp_path, err)) {
        std::remove(tmp_path.c_str());
        set_json(res, error_body(err), 400);
        return;
    }
    CompiledTags compiled;
    if (!compile_tags(uploaded, compiled, err)) {
        std::remove(tmp_path.c_str());
        set_json(res, error_body(err), 400);
        return;
    }

    const std::string bak_path = config_path_ + ".bak";
    std::remove(bak_path.c_str());
    std::rename(config_path_.c_str(), bak_path.c_str());
    std::remove(config_path_.c_str());       // Windows 下 rename 目标须不存在
    if (std::rename(tmp_path.c_str(), config_path_.c_str()) != 0) {
        std::remove(tmp_path.c_str());
        set_json(res, error_body("save config failed"), 500);
        return;
    }

    json body;
    body["Status"] = "saved";
    body["Bytes"] = static_cast<int64_t>(req.body.size());
    body["Message"] = "restart to apply";
    set_json(res, body);
}

void ApiServer::handle_control_post(const httplib::Request& req, httplib::Response& res) {
    json body;
    std::string cmd_id;
    int do_no = -1;
    std::string power;
    try {
        body = json::parse(req.body);
        if (!body.is_object() || !body.contains("cmd_id") ||
            !body["cmd_id"].is_string() || !body.contains("do") ||
            !body["do"].is_number_integer() || !body.contains("power") ||
            !body["power"].is_string()) {
            set_json(res, error_body("invalid param"), 400);
            return;
        }
        cmd_id = body["cmd_id"].get<std::string>();
        do_no = body["do"].get<int>();
        power = body["power"].get<std::string>();
    } catch (const std::exception&) {
        set_json(res, error_body("invalid param"), 400);
        return;
    }
    if (cmd_id.empty() || cmd_id.size() > 64 ||
        do_no < 0 || do_no >= ControlLoop::kIoCount ||
        (power != "on" && power != "off")) {
        set_json(res, error_body("invalid param"), 400);
        return;
    }

    const std::string signature =
        "do=" + std::to_string(do_no) + "&power=" + power;

    // 幂等查重：同 id 同参数重发缓存回执；同 id 不同参数报冲突
    {
        std::lock_guard<std::mutex> lock(cache_mtx_);
        purge_cache(epoch_ms());
        const auto it = cache_.find(cmd_id);
        if (it != cache_.end()) {
            if (it->second.signature != signature) {
                set_json(res, error_body("id conflict"), 409);
            } else {
                res.status = 200;
                res.set_content(it->second.response, "application/json; charset=utf-8");
            }
            return;
        }
    }

    if (!executor_) {
        set_json(res, error_body("control not running"), 503);
        return;
    }

    // 忙锁：与 console 共用 ControlLoop 的串行化，这里先快速失败
    std::unique_lock<std::mutex> busy(ctl_mtx_, std::try_to_lock);
    if (!busy.owns_lock()) {
        set_json(res, error_body("device busy"), 409);
        return;
    }

    ControlRequest request;
    request.do_no = static_cast<uint8_t>(do_no);
    request.target = (power == "on");          // 逻辑语义，nc 由 ControlLoop 换算
    request.manual = true;                     // HTTP 视为人工命令，开启人工优先窗口
    const ControlResult result = executor_(request);

    json result_body;
    result_body["do"] = do_no;
    result_body["power"] = power;
    if (result.actual_di >= 0) result_body["actual_di"] = result.actual_di;

    json receipt;
    receipt["CommandId"] = cmd_id;
    receipt["Status"] = result.ok ? "done" : "error";
    receipt["Message"] = control_error_text(result.err_code);
    receipt["Result"] = result_body;
    receipt["Timestamp"] = epoch_ms();
    const std::string text = receipt.dump();

    {
        std::lock_guard<std::mutex> lock(cache_mtx_);
        const int64_t now = epoch_ms();
        purge_cache(now);
        CacheEntry entry;
        entry.signature = signature;
        entry.response = text;
        entry.ts_ms = now;
        cache_[cmd_id] = std::move(entry);
        if (cache_.size() > kCacheLimit) {
            auto oldest = cache_.begin();
            for (auto it = cache_.begin(); it != cache_.end(); ++it) {
                if (it->second.ts_ms < oldest->second.ts_ms) oldest = it;
            }
            cache_.erase(oldest);
        }
    }

    busy.unlock();
    res.status = 200;
    res.set_content(text, "application/json; charset=utf-8");
}

void ApiServer::handle_control_query(const httplib::Request& req, httplib::Response& res) {
    if (req.matches.size() < 2) {
        set_json(res, error_body("not found"), 404);
        return;
    }
    const std::string cmd_id = req.matches[1];
    std::lock_guard<std::mutex> lock(cache_mtx_);
    purge_cache(epoch_ms());
    const auto it = cache_.find(cmd_id);
    if (it == cache_.end()) {
        set_json(res, error_body("not found"), 404);
        return;
    }
    res.status = 200;
    res.set_content(it->second.response, "application/json; charset=utf-8");
}

void ApiServer::purge_cache(int64_t now) {
    for (auto it = cache_.begin(); it != cache_.end();) {
        if (now - it->second.ts_ms > kCacheTtlMs) it = cache_.erase(it);
        else ++it;
    }
}

std::string ApiServer::build_snap_json() const {
    const std::vector<PointValue> values =
        values_ ? values_() : std::vector<PointValue>();

    json root;
    root["seq"] = ++api_frame_seq_;
    root["ts"] = epoch_ms();

    json points = json::array();
    for (const TagDef& tag : tags_->table.tags) {
        const PointValue* value = tag.id < values.size() ? &values[tag.id] : nullptr;
        points.push_back(point_json(tag.id, tag_name(tag), tag_label(tag), value,
                                    tag.reg->unit));
    }
    root["points"] = std::move(points);

    json computed = json::array();
    for (const ComputedTagDef& def : tags_->computed) {
        if (def.id >= values.size()) break;
        const FormulaConfig& formula = *def.formula;
        computed.push_back(point_json(def.id, formula.name, display_name(formula),
                                      &values[def.id], formula.unit));
    }
    root["computed"] = std::move(computed);

    if (control_ != nullptr) {
        const ControlConfig* control_cfg =
            (config_ != nullptr && config_->has_control()) ? &config_->control() : nullptr;
        json di = json::array();
        json do_list = json::array();
        for (int i = 0; i < ControlLoop::kIoCount; ++i) {
            const uint8_t no = static_cast<uint8_t>(i);

            const ControlIoValue di_value = control_->di(no);
            json item;
            item["value"] = di_value.value ? 1 : 0;
            item["quality"] = quality_text(di_value.quality);
            item["ts"] = di_value.ts_ms;
            if (control_cfg != nullptr) {
                const DIChannelConfig* ch = find_di_channel(*control_cfg, no);
                if (ch != nullptr) {
                    item["name"] = ch->name;
                    item["label"] = ch->label;
                }
            }
            di.push_back(std::move(item));

            const ControlIoValue do_value = control_->do_state(no);
            const DOChannelConfig* do_ch =
                control_cfg != nullptr ? find_do_channel(*control_cfg, no) : nullptr;
            const bool do_logical = do_value.value != (do_ch != nullptr && do_ch->nc);
            json do_item;
            do_item["value"] = do_logical ? 1 : 0;    // 逻辑态
            do_item["raw"] = do_value.value ? 1 : 0;  // 物理线圈原值
            do_item["quality"] = quality_text(do_value.quality);
            do_item["ts"] = do_value.ts_ms;
            do_item["override_until"] = control_->manual_override_until(no);
            if (do_ch != nullptr) {
                do_item["name"] = do_ch->name;
                do_item["label"] = do_ch->label;
            }
            do_list.push_back(std::move(do_item));
        }
        json control;
        control["di_mask"] = control_->di_mask();
        control["do_mask"] = control_->do_mask();
        control["di"] = std::move(di);
        control["do"] = std::move(do_list);
        root["control"] = std::move(control);
    } else {
        root["control"] = nullptr;
    }

    return root.dump();
}

std::string ApiServer::build_control_json() const {
    const ControlConfig* control_cfg =
        (config_ != nullptr && config_->has_control()) ? &config_->control() : nullptr;

    json root;
    root["model"] = control_cfg != nullptr ? control_cfg->model : "";
    root["timestamp"] = epoch_ms();

    json do_list = json::array();
    json di_list = json::array();
    if (control_cfg != nullptr) {
        for (const auto& ch : control_cfg->do_channels) {
            json item;
            item["do_no"] = ch.do_no;
            item["name"] = ch.name;
            item["label"] = ch.label;
            item["power_on"] = ch.power_on;
            item["nc"] = ch.nc;
            if (ch.confirm_di >= 0) {
                json confirm;
                confirm["di"] = ch.confirm_di;
                confirm["status"] = ch.confirm_value != 0 ? "on" : "off";
                item["confirm"] = std::move(confirm);
            }
            json status;
            status["1"] = ch.on_text;
            status["0"] = ch.off_text;
            item["status"] = std::move(status);
            do_list.push_back(std::move(item));
        }
        for (const auto& ch : control_cfg->di_channels) {
            json item;
            item["di_no"] = ch.di_no;
            item["name"] = ch.name;
            item["label"] = ch.label;
            json status;
            status["1"] = ch.on_text;
            status["0"] = ch.off_text;
            item["status"] = std::move(status);
            di_list.push_back(std::move(item));
        }
    }
    root["do"] = std::move(do_list);
    root["di"] = std::move(di_list);
    return root.dump();
}

std::string ApiServer::build_alarm_json() const {
    json root;
    json rules = json::array();
    if (config_ != nullptr) {
        for (const auto& rule : config_->alarm_rules()) {
            json item;
            item["code"] = rule.code;
            item["name"] = rule.name;
            item["label"] = display_name(rule);
            item["enable"] = rule.enable;
            item["delay"] = rule.delay;
            item["tag"] = rule.tag;

            json cond;
            if (rule.condition.type == AlarmCondition::Type::Status) {
                cond["type"] = "status";
                cond["value"] = rule.condition.value;
            } else if (rule.condition.has_max) {
                cond["type"] = "limit";
                cond["max"] = rule.condition.max_value;
            } else {
                cond["type"] = "limit";
                cond["min"] = rule.condition.min_value;
            }
            item["condition"] = std::move(cond);

            if (rule.has_linkage) {
                json linkage;
                linkage["do_no"] = rule.linkage.do_no;
                linkage["target"] = rule.linkage.target;
                linkage["restore"] = rule.linkage.restore;
                item["linkage"] = std::move(linkage);
            }
            rules.push_back(std::move(item));
        }
    }
    root["count"] = rules.size();
    root["rules"] = std::move(rules);
    root["timestamp"] = epoch_ms();
    return root.dump();
}

void ApiServer::broadcast_loop(int interval_ms) {
    const int interval = interval_ms > 0 ? interval_ms : 1000;
    while (!stop_) {
        {
            std::unique_lock<std::mutex> lock(snap_mtx_);
            if (snap_cv_.wait_for(lock, std::chrono::milliseconds(interval),
                                  [this] { return stop_.load(); })) {
                break;
            }
        }
        const std::string snapshot = build_snap_json();
        {
            std::lock_guard<std::mutex> lock(snap_mtx_);
            snap_json_ = snapshot;
            ++snap_version_;
        }
        snap_cv_.notify_all();
    }
}

bool ApiServer::stream_pump(httplib::DataSink& sink) {
    uint64_t last_version = 0;
    uint64_t last_alarm = 0;
    bool first = true;
    while (!stop_) {
        std::vector<std::string> frames;
        {
            std::unique_lock<std::mutex> lock(snap_mtx_);
            if (!first) {
                const bool changed = snap_cv_.wait_for(
                    lock, std::chrono::milliseconds(kPingIntervalMs),
                    [this, last_version, last_alarm] {
                        return stop_.load() || snap_version_ != last_version ||
                               alarm_seq_ != last_alarm;
                    });
                if (stop_) return false;
                if (!changed) {
                    lock.unlock();
                    static const char kPing[] = ": ping\n\n";
                    if (!sink.write(kPing, sizeof(kPing) - 1)) return false;
                    continue;
                }
            }
            // 报警先于快照；新连接从头补发队列内最近报警（不足 64 条时不丢）
            for (const auto& entry : alarm_events_) {
                if (entry.first <= last_alarm) continue;
                last_alarm = entry.first;
                frames.push_back("event: alarm\ndata: " +
                                 alarm_json(*tags_, *config_, entry.second) + "\n\n");
            }
            if (first || snap_version_ != last_version) {
                frames.push_back("event: snap\ndata: " + snap_json_ + "\n\n");
                last_version = snap_version_;
            }
            first = false;
        }
        for (const auto& frame : frames) {
            if (!sink.write(frame.data(), frame.size())) return false;
        }
    }
    return false;
}
