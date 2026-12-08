#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "bus/ModbusClient.h"
#include "snap/PointValue.h"
#include "tag/ModbusConfig.h"
#include "tag/TagCompiler.h"

// 单串口采集引擎：按 poll_interval 周期轮询本端口所有设备，
// 按块批量读寄存器，解码成 PointValue 后通过回调交出整帧。
// 传入的 PortConfig / CompiledTags 必须比本对象活得久。
class AcquisitionEngine {
public:
    using FrameCallback = std::function<void(const AcquisitionFrame&)>;

    /**
     * @brief 构造采集引擎（未启动状态）。
     */
    AcquisitionEngine();

    /**
     * @brief 析构：若仍在运行则先停止线程。
     */
    ~AcquisitionEngine();

    AcquisitionEngine(const AcquisitionEngine&) = delete;
    AcquisitionEngine& operator=(const AcquisitionEngine&) = delete;

    /**
     * @brief 启动采集：生成计划、建立连接并启动轮询线程。
     * @param[in]  port     本端口配置，生命周期须长于引擎。
     * @param[in]  tags     全局编译点表，生命周期须长于引擎。
     * @param[in]  on_frame 整帧回调，在采集线程内同步调用。
     * @param[out] error    失败原因。
     * @return 成功返回 true。
     */
    bool start(const PortConfig& port, const CompiledTags& tags,
               FrameCallback on_frame, std::string& error);

    /**
     * @brief 停止轮询并等待线程退出（可重复调用）。
     */
    void stop();

    /**
     * @brief 是否正在运行。
     */
    bool running() const { return running_; }

private:
    struct RegGroup {
        const RegisterConfig* reg = nullptr;
        int                   word_offset = 0;   // 在 block 窗口内的偏移
        std::vector<uint32_t> tag_ids;
    };
    struct BlockPlan {
        const BlockConfig*    block = nullptr;
        std::vector<RegGroup> regs;
        int                   fail_count = 0;   // 连续读取失败次数（成功清零）
        int64_t               next_try_ms = 0;  // 退避期内不读（下次允许重试时间）
    };
    struct ChannelPlan {
        int                   slave_id = 0;
        std::vector<BlockPlan> blocks;
    };

    /**
     * @brief 由配置生成本引擎的三层采集计划（通道/块/寄存器组）。
     * @param[out] error 失败原因（如计划为空）。
     * @return 成功返回 true。
     */
    bool build_plan(std::string& error);

    /**
     * @brief 按 port_settings 建立 RTU 或 TCP 连接。
     * @param[out] error 失败原因。
     * @return 成功返回 true。
     */
    bool open_client(std::string& error);

    /**
     * @brief 轮询线程主函数：绝对节拍调度，处理落后时不追赶。
     */
    void run();

    /**
     * @brief 执行一轮采集（逐通道/块读取、解码）并回调整帧。
     */
    void poll_once();

    const PortConfig*   port_ = nullptr;
    const CompiledTags* tags_ = nullptr;
    FrameCallback       callback_;
    std::vector<ChannelPlan> plan_;
    AcquisitionFrame    frame_;

    ModbusClient client_;
    std::thread  thread_;
    std::mutex   mutex_;
    std::condition_variable cv_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    uint32_t seq_ = 0;

    int     fail_streak_ = 0;        // 连续整轮读取失败次数（任一成功即清零）
    bool    reopen_pending_ = false; // 等待重连（连接已关闭）
    bool    link_down_ = false;      // 已打印中断日志，恢复时再打印一次
    int64_t next_open_ms_ = 0;       // 下次重连尝试时间
    int64_t reopen_interval_ms_ = 5000; // 重连退避：5s 起步，连续失败拉长到 30s
};
