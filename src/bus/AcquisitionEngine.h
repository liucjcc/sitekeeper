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

    AcquisitionEngine();
    ~AcquisitionEngine();

    AcquisitionEngine(const AcquisitionEngine&) = delete;
    AcquisitionEngine& operator=(const AcquisitionEngine&) = delete;

    bool start(const PortConfig& port, const CompiledTags& tags,
               FrameCallback on_frame, std::string& error);
    void stop();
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
    };
    struct ChannelPlan {
        int                   slave_id = 0;
        std::vector<BlockPlan> blocks;
    };

    bool build_plan(std::string& error);
    bool open_client(std::string& error);
    void run();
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
};
