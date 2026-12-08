#pragma once

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "alarm/AlarmService.h"
#include "api/ApiServer.h"
#include "app/AppConfig.h"
#include "bus/AcquisitionEngine.h"
#include "console/ConsoleServer.h"
#include "control/ControlLoop.h"
#include "snap/SnapshotStore.h"
#include "tag/ModbusConfig.h"
#include "tag/TagCompiler.h"

// 顶层组装者：加载配置、创建采集引擎/控制回路/告警/控制台/API 服务。
// 只负责接线和生命周期，不放业务逻辑。
class AppManager {
public:
    AppManager() = default;

    /**
     * @brief 析构：停止所有线程与连接。
     */
    ~AppManager();

    /**
     * @brief 加载配置、编译点表并启动采集引擎与控制回路。
     * @param[in]  config_path     Modbus 设备配置文件路径。
     * @param[in]  app_config_path 对外交互配置文件路径（app_config.json）。
     * @param[out] error           失败原因。
     * @return 至少有一个采集引擎可用时返回 true。
     */
    bool start(const std::string& config_path, const std::string& app_config_path,
               std::string& error);

    /**
     * @brief 停止控制线程、控制回路与全部采集引擎（可重复调用）。
     */
    void stop();

    /**
     * @brief 全局最新值快照。
     */
    SnapshotStore& snapshot() { return snap_; }

    /**
     * @brief 编译后的点表。
     */
    const CompiledTags& compiled() const { return compiled_; }

    /**
     * @brief 控制回路。
     */
    ControlLoop& control() { return control_; }

    /**
     * @brief 打印当前快照（采集点位最新值）。
     */
    void print_snapshot();

    /**
     * @brief 打印控制位图与 DI/DO 明细（未启动时不输出）。
     */
    void print_control();

private:
    /**
     * @brief 控制轮询线程：按 interval_ms 周期调用 poll_di()。
     * @param[in] interval_ms 轮询周期（毫秒）。
     */
    void control_thread(int interval_ms);

    /**
     * @brief 按通道分组打印编译点表（启动时调用一次）。
     */
    void print_compiled_tags() const;

    ModbusConfig modbus_config_;
    AppConfig app_config_;
    CompiledTags compiled_;
    std::string config_path_;
    SnapshotStore snap_;
    ControlLoop control_;
    AlarmService alarm_;
    ConsoleServer console_;
    ApiServer api_;
    std::vector<std::unique_ptr<AcquisitionEngine>> engines_;

    std::thread control_thread_;
    std::mutex control_mtx_;
    std::condition_variable control_cv_;
    std::atomic_bool control_stop_{false};
};
