#include "alarm/AlarmService.h"

#include <chrono>
#include <iostream>
#include <utility>

namespace {

const int kScanIntervalMs = 500;    // 告警扫描周期

bool has_enabled_linkage(const ModbusConfig& config) {
    for (const auto& rule : config.alarm_rules()) {
        if (rule.enable && rule.has_linkage) return true;
    }
    return false;
}

} // namespace

AlarmService::~AlarmService() {
    stop();
}

bool AlarmService::start(const ModbusConfig& config, const CompiledTags& tags,
                         ValuesSource values, EventCallback on_event,
                         Executor executor, DOStateRead read_do,
                         ManualCheck manual_override, std::string& error) {
    error.clear();
    if (running_) {
        error = "告警模块已在运行";
        return false;
    }

    evaluator_.reset(new AlarmEvaluator());
    if (!evaluator_->start(config, tags, error)) {
        evaluator_.reset();
        return false;
    }
    values_ = std::move(values);
    event_cb_ = std::move(on_event);

    if (has_enabled_linkage(config)) {
        if (!executor || !read_do) {
            std::cout << "联动未启动：控制回路不可用\n";
        }
        else if (!linkage_.start(config, std::move(executor),
                                 std::move(read_do), std::move(manual_override),
                                 error)) {
            evaluator_.reset();
            return false;
        }
    }

    evaluator_->set_callback([this](const AlarmState& state) {
        if (event_cb_) event_cb_(state);
        linkage_.on_alarm(state);
    });

    stop_ = false;
    running_ = true;
    thread_ = std::thread(&AlarmService::scan_loop, this);
    return true;
}

void AlarmService::stop() {
    if (!running_) return;
    stop_ = true;
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    linkage_.stop();
    running_ = false;
}

void AlarmService::scan_loop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        cv_.wait_for(lock, std::chrono::milliseconds(kScanIntervalMs),
                     [this] { return stop_.load(); });
        if (stop_) break;
        lock.unlock();
        evaluator_->evaluate(values_());
        lock.lock();
    }
}
