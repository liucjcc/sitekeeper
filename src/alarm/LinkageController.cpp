#include "alarm/LinkageController.h"

#include <chrono>
#include <iostream>
#include <sstream>
#include <utility>

LinkageController::~LinkageController() {
    stop();
}

bool LinkageController::start(const ModbusConfig& config, Executor executor,
                              DOStateRead read_do, std::string& error) {
    error.clear();
    if (running_) {
        error = "联动模块已在运行";
        return false;
    }
    rules_.clear();

    const std::vector<AlarmRuleConfig>& cfgs = config.alarm_rules();
    for (std::size_t i = 0; i < cfgs.size(); ++i) {
        const AlarmRuleConfig& cfg = cfgs[i];
        if (!cfg.enable || !cfg.has_linkage) continue;

        Rule rule;
        rule.cfg = &cfg;
        rule.rule_index = static_cast<uint32_t>(i);
        rules_.push_back(rule);

        std::cout << "[联动] 规则 " << display_name(cfg)
                  << ": 报警 -> DO" << cfg.linkage.do_no
                  << "=" << (cfg.linkage.target ? 1 : 0)
                  << (cfg.linkage.restore ? "，恢复复位" : "，恢复不复位") << "\n";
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
            if (rule.rule_index != state.rule_index) continue;
            const bool active = state.level != AlarmLevel::None;
            if (active == rule.active) continue;
            if (!active && rule.cfg->linkage.restore) rule.restore_pending = true;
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
        const AlarmRuleConfig* rule;
        bool restore;
    };
    std::vector<Candidate> candidates;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& rule : rules_) {
            if (rule.active) {
                candidates.push_back(Candidate{rule.cfg, false});
            } else if (rule.restore_pending) {
                rule.restore_pending = false;
                candidates.push_back(Candidate{rule.cfg, true});
            }
        }
    }

    for (const auto& candidate : candidates) {
        const LinkageAction& action = candidate.rule->linkage;
        const bool target = candidate.restore ? !action.target : action.target;

        // 已到位不重复下发：告警保持期间只核对，不刷写
        const ControlIoValue current = read_do_(static_cast<uint8_t>(action.do_no));
        if (current.quality == Quality::Good && current.value == target) {
            continue;
        }

        ControlRequest request;
        request.cmd_id = next_cmd_id_++;
        request.do_no = static_cast<uint8_t>(action.do_no);
        request.target = target;
        const ControlResult result = executor_(request);

        std::ostringstream line;
        line << "[联动] " << display_name(*candidate.rule)
             << (candidate.restore ? " 复位" : " 动作")
             << " DO" << action.do_no
             << " -> " << (target ? 1 : 0)
             << " ok=" << (result.ok ? 1 : 0);
        if (result.actual_di >= 0) line << " di=" << result.actual_di;
        if (!result.ok) line << " err=" << static_cast<int>(result.err_code);
        line << "\n";
        std::cout << line.str();
    }
}
