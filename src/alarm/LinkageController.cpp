#include "alarm/LinkageController.h"

#include <chrono>
#include <iostream>
#include <sstream>
#include <utility>

namespace {

const char* level_name(AlarmLevel level) {
    switch (level) {
    case AlarmLevel::Low:  return "低";
    case AlarmLevel::High: return "高";
    default:               return "无";
    }
}

} // namespace

LinkageController::~LinkageController() {
    stop();
}

bool LinkageController::start(const ModbusConfig& config, const CompiledTags& tags,
                              Executor executor, DOStateRead read_do, std::string& error) {
    error.clear();
    if (running_) {
        error = "联动模块已在运行";
        return false;
    }
    rules_.clear();

    for (const auto& rule : config.linkages()) {
        if (!rule.enable) continue;
        const std::string rwhere = "联动规则 '" + display_name(rule) + "'";

        // 按 name 定位通道（跨端口重名视为配置错误）
        const ChannelConfig* channel = nullptr;
        int channel_matches = 0;
        for (const auto& port : config.ports()) {
            for (const auto& ch : port.channels) {
                if (ch.name == rule.channel) {
                    channel = &ch;
                    ++channel_matches;
                }
            }
        }
        if (channel_matches == 0) {
            error = rwhere + ": 找不到通道 name '" + rule.channel + "'";
            return false;
        }
        if (channel_matches > 1) {
            error = rwhere + ": 通道 name '" + rule.channel + "' 在多个端口中重名";
            return false;
        }

        // 通道内按 name 定位寄存器（通道内重名视为配置错误）
        const RegisterConfig* reg = nullptr;
        int reg_matches = 0;
        for (const auto& blk : channel->blocks) {
            for (const auto& r : blk.registers) {
                if (r.name == rule.reg) {
                    reg = &r;
                    ++reg_matches;
                }
            }
        }
        if (reg_matches == 0) {
            error = rwhere + ": 通道 '" + rule.channel + "' 中找不到寄存器 name '"
                    + rule.reg + "'";
            return false;
        }
        if (reg_matches > 1) {
            error = rwhere + ": 寄存器 name '" + rule.reg + "' 在通道内重名";
            return false;
        }
        if (!reg->has_limit && !reg->alarm.enable) {
            error = rwhere + ": 触发点没有 limit 限值或位报警（alarm）";
            return false;
        }

        // 定位承载报警状态的点位：位报警优先取 alarm.bit 对应的位点位
        // （带 bits 的寄存器只有位点位），否则取整寄存器点位
        const TagDef* tag = nullptr;
        const TagDef* whole = nullptr;
        for (const auto& t : tags.table.tags) {
            if (t.channel_id != channel->id || t.reg != reg) continue;
            if (reg->alarm.enable && t.bit_index == reg->alarm.bit) {
                tag = &t;
                break;
            }
            if (t.bit_index < 0) whole = &t;
        }
        if (tag == nullptr) tag = whole;
        if (tag == nullptr) {
            error = rwhere + ": 触发点没有可用点位（带 bits 的寄存器需配置 alarm.bit 指向其中一位）";
            return false;
        }

        Rule r;
        r.cfg = &rule;
        r.tag_id = tag->id;
        r.trigger = rule.high ? AlarmLevel::High : AlarmLevel::Low;
        rules_.push_back(r);

        std::cout << "[联动] 规则 " << display_name(rule)
                  << ": tag " << tag->id << " (" << level_name(r.trigger) << ") -> DO"
                  << rule.do_no << "=" << (rule.target ? 1 : 0)
                  << (rule.restore ? "，恢复复位" : "，恢复不复位") << "\n";
    }

    executor_ = std::move(executor);
    read_do_ = std::move(read_do);
    stop_ = false;
    running_ = true;
    thread_ = std::thread(&LinkageController::worker_main, this);
    return true;
}

void LinkageController::stop() {
    if (!running_) return;
    stop_ = true;
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    running_ = false;
}

void LinkageController::on_alarm(const AlarmState& state) {
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& rule : rules_) {
            if (rule.tag_id != state.tag_id) continue;
            const bool active = (state.level == rule.trigger);
            if (active == rule.active) continue;
            if (!active && rule.cfg->restore) rule.restore_pending = true;
            rule.active = active;
            notify = true;
        }
    }
    if (notify) cv_.notify_all();
}

void LinkageController::worker_main() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        cv_.wait_for(lock, std::chrono::milliseconds(500),
                     [this] { return stop_.load(); });
        if (stop_) break;
        lock.unlock();
        enforce_once();
        lock.lock();
    }
}

void LinkageController::enforce_once() {
    struct Candidate {
        const LinkageConfig* cfg;
        bool target;
        bool restore;
    };
    std::vector<Candidate> candidates;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& rule : rules_) {
            if (rule.active) {
                candidates.push_back(Candidate{rule.cfg, rule.cfg->target, false});
            } else if (rule.restore_pending) {
                rule.restore_pending = false;
                candidates.push_back(Candidate{rule.cfg, !rule.cfg->target, true});
            }
        }
    }

    for (const auto& candidate : candidates) {
        // 已到位不重复下发：告警保持期间只核对，不刷写
        const ControlIoValue current = read_do_(static_cast<uint8_t>(candidate.cfg->do_no));
        if (current.quality == Quality::Good && current.value == candidate.target) {
            continue;
        }

        ControlRequest request;
        request.cmd_id = next_cmd_id_++;
        request.do_no = static_cast<uint8_t>(candidate.cfg->do_no);
        request.target = candidate.target;
        const ControlResult result = executor_(request);

        std::ostringstream line;
        line << "[联动] " << display_name(*candidate.cfg)
             << (candidate.restore ? " 复位" : " 动作")
             << " DO" << candidate.cfg->do_no
             << " -> " << (candidate.target ? 1 : 0)
             << " ok=" << (result.ok ? 1 : 0);
        if (result.actual_di >= 0) line << " di=" << result.actual_di;
        if (!result.ok) line << " err=" << static_cast<int>(result.err_code);
        line << "\n";
        std::cout << line.str();
    }
}
