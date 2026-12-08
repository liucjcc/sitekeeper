#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "alarm/AlarmEvaluator.h"
#include "control/ControlTypes.h"
#include "tag/ModbusConfig.h"

// 现场联动：报警规则（带 linkage）触发 → 控制 DO。
// 触发保持期间持续纠偏（人工关了会被重新打开）；恢复按规则的 restore
// 决定是否写反向值复位（一次性动作）。
// on_alarm() 由采集线程调用，只更新状态不阻塞；所有命令在内部工作线程执行
// （execute() 最长阻塞到 DI 确认超时），组件之间通过注入回调解耦。
class LinkageController
{
public:
    using Executor    = std::function<ControlResult(const ControlRequest&)>;
    using DOStateRead = std::function<ControlIoValue(uint8_t)>;

    LinkageController() = default;

    /**
     * @brief 析构：停止纠偏线程。
     */
    ~LinkageController();

    LinkageController(const LinkageController&) = delete;
    LinkageController& operator=(const LinkageController&) = delete;

    /**
     * @brief 收集配置中启用且带 linkage 的报警规则，启动纠偏线程。
     * @param[in]  config   已加载的配置，生命周期须长于本对象。
     * @param[in]  executor 控制执行器（通常包 ControlLoop::execute）。
     * @param[in]  read_do  DO 状态读取器（通常包 ControlLoop::do_state）。
     * @param[out] error    失败原因。
     * @return 成功返回 true。
     */
    bool start(const ModbusConfig& config, Executor executor, DOStateRead read_do,
               std::string& error);

    /**
     * @brief 停止纠偏线程（可重复调用）。
     */
    void stop();

    /**
     * @brief 接收某条报警规则的等级变化（采集线程调用，不阻塞）。
     * @param[in] state 变化后的规则状态。
     */
    void on_alarm(const AlarmState& state);

private:
    struct Rule {
        const AlarmRuleConfig* cfg = nullptr;   // 指向 config 内的规则，生命周期由调用方保证
        uint32_t   rule_index = 0;
        bool       active = false;              // 当前处于报警（level != None）
        bool       restore_pending = false;     // 告警刚恢复且规则要求复位
    };

    /**
     * @brief 工作线程：周期核对规则状态并下发必要的控制命令。
     */
    void worker_main();

    /**
     * @brief 执行一轮纠偏：active 规则保持目标值，恢复规则一次性复位。
     */
    void enforce_once();

    std::vector<Rule> rules_;
    Executor executor_;
    DOStateRead read_do_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic_bool stop_{false};
    bool running_ = false;
    uint64_t next_cmd_id_ = 1;              // 仅工作线程使用
};
