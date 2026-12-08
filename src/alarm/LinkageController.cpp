#include "alarm/LinkageController.h"

#include <chrono>
#include <iostream>
#include <sstream>
#include <utility>

namespace {

const int64_t kRetryBackoffMs[] = {2000, 5000, 15000, 60000};   // 连续失败退避
const int kRetryBackoffSteps = 4;

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

} // namespace

LinkageController::~LinkageController() {
    stop();
}

bool LinkageController::start(const ModbusConfig& config, Executor executor,
                              DOStateRead read_do, ManualCheck manual_override,
                              std::string& error) {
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
    manual_override_ = std::move(manual_override);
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
            rule.fail_count = 0;
            rule.next_try_ms = 0;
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
        Rule* rule;
        bool restore;
    };
    std::vector<Candidate> candidates;
    const int64_t now = now_ms();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& rule : rules_) {
            if (rule.next_try_ms > now) continue;   // 退避中，下轮再看
            if (rule.active) {
                candidates.push_back(Candidate{&rule, false});
            } else if (rule.restore_pending) {
                // 不在此消费：窗口跳过或执行失败时须保留，下轮补发
                candidates.push_back(Candidate{&rule, true});
            }
        }
    }

    for (const auto& candidate : candidates) {
        Rule& rule = *candidate.rule;
        const LinkageAction& action = rule.cfg->linkage;
        const bool target = candidate.restore ? !action.target : action.target;

        // 人工优先窗口内不纠偏：动作与恢复都跳过；恢复保持 pending，窗口到期后补发
        if (manual_override_ &&
            manual_override_(static_cast<uint8_t>(action.do_no))) {
            continue;
        }

        // 收集后状态可能已变：恢复前复核仍在待复位、未重新告警，且同 DO 无其他规则告警中
        if (candidate.restore) {
            bool pending = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                pending = rule.restore_pending && !rule.active;
                if (pending) {
                    for (const auto& other : rules_) {
                        if (&other != &rule && other.active &&
                            other.cfg->linkage.do_no == action.do_no) {
                            pending = false;   // 同 DO 仍有告警规则，复位暂缓
                            break;
                        }
                    }
                }
            }
            if (!pending) continue;
        }

        // 已到位不重复下发：告警保持期间只核对，不刷写
        const ControlIoValue current = read_do_(static_cast<uint8_t>(action.do_no));
        if (current.quality == Quality::Good && current.value == target) {
            std::lock_guard<std::mutex> lock(mutex_);
            rule.fail_count = 0;
            rule.next_try_ms = 0;
            if (candidate.restore) rule.restore_pending = false;
            continue;
        }

        ControlRequest request;
        request.cmd_id = next_cmd_id_++;
        request.do_no = static_cast<uint8_t>(action.do_no);
        request.target = target;
        const ControlResult result = executor_(request);

        std::ostringstream line;
        line << "[联动] " << display_name(*rule.cfg)
             << (candidate.restore ? " 复位" : " 动作")
             << " DO" << action.do_no
             << " -> " << (target ? 1 : 0)
             << " ok=" << (result.ok ? 1 : 0);
        if (result.actual_di >= 0) line << " di=" << result.actual_di;
        if (!result.ok) line << " err=" << static_cast<int>(result.err_code);

        // 成功清零退避；失败按 2s/5s/15s/60s 退避重试，pending 保留待补发
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (result.ok) {
                rule.fail_count = 0;
                rule.next_try_ms = 0;
                if (candidate.restore) rule.restore_pending = false;
            } else {
                ++rule.fail_count;
                int idx = rule.fail_count - 1;
                if (idx >= kRetryBackoffSteps) idx = kRetryBackoffSteps - 1;
                rule.next_try_ms = now_ms() + kRetryBackoffMs[idx];
                line << " retry=" << rule.fail_count;
            }
        }
        line << "\n";
        std::cout << line.str();
    }
}
