#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "alarm/AlarmEvaluator.h"
#include "alarm/LinkageController.h"
#include "snap/PointValue.h"
#include "tag/ModbusConfig.h"
#include "tag/TagCompiler.h"

// 告警联动模块：位于采集与控制之上。
// 周期拉取全局快照值 → 按报警规则判断等级变化 → 带 linkage 的规则联动控制 DO。
// 不直接依赖采集/控制实现：快照提供者、执行器、DO 状态读取均由 AppManager 注入。
class AlarmService
{
public:
    using ValuesSource  = std::function<std::vector<PointValue>()>;
    using EventCallback = AlarmEvaluator::AlarmCallback;
    using Executor = LinkageController::Executor;
    using DOStateRead   = LinkageController::DOStateRead;
    using ManualCheck   = LinkageController::ManualCheck;

    AlarmService() = default;

    /**
     * @brief 析构：停止扫描线程与联动。
     */
    ~AlarmService();

    AlarmService(const AlarmService&) = delete;
    AlarmService& operator=(const AlarmService&) = delete;

    /**
     * @brief 启动扫描线程；存在启用且带 linkage 的报警规则时一并启动联动。
     * @param[in]  config   已加载的配置，生命周期须长于本对象。
     * @param[in]  tags     编译点表，生命周期须长于本对象。
     * @param[in]  values   快照值提供者（通常包 SnapshotStore::all）。
     * @param[in]  on_event 告警等级变化回调（打印/上传用），可为空。
     * @param[in]  executor 控制执行器；有联动规则时必须提供。
     * @param[in]  read_do  DO 状态读取器；有联动规则时必须提供。
     * @param[in]  manual_override 人工优先窗口检查（为空 = 联动不跳过）。
     * @param[out] error    失败原因。
     * @return 成功返回 true。
     */
	bool start(const ModbusConfig& config, const CompiledTags& tags,
		ValuesSource values, EventCallback on_event,
        Executor executor, DOStateRead read_do, ManualCheck manual_override,
        std::string& error);

    /**
     * @brief 停止扫描线程与联动（可重复调用）。
     */
    void stop();

private:
    /**
     * @brief 扫描线程：周期拉取快照并评估告警（回调内驱动联动）。
     */
    void scan_loop();

    std::unique_ptr<AlarmEvaluator> evaluator_;
    LinkageController linkage_;
    ValuesSource values_;
    EventCallback event_cb_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic_bool stop_{false};
    bool running_ = false;
};
