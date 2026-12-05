#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

#include "bus/ModbusClient.h"
#include "loop/ControlConfig.h"
#include "loop/ControlTypes.h"

// 控制回路：专用串口上的 8 路 DO / 8 路 DI 模块。
// 不持有线程：execute() 同步完成"写 DO + 等 DI 反馈"，
// poll_di() 由外部调度按 di_poll_interval_ms 周期调用，用于平时刷新 DI 缓存。
class ControlLoop
{
public:
    static const int kIoCount = 8;

    ControlLoop();
    ~ControlLoop();

    ControlLoop(const ControlLoop&) = delete;
    ControlLoop& operator=(const ControlLoop&) = delete;

    bool start(const ControlConfig& config, std::string& error);
    void stop();
    bool running() const { return running_; }

    ControlResult execute(const ControlRequest& request);
    void poll_di();

    ControlIoValue di(uint8_t di_no) const;
    ControlIoValue do_state(uint8_t do_no) const;

private:
    const DoChannelConfig* find_do(uint8_t do_no) const;
    bool open_client(std::string& error);
    bool read_di_block(uint8_t* bits);
    void mark_di_timeout();
    int read_di_bit(int di_no, bool& ok);

    ControlConfig config_;
    ModbusClient client_;
    mutable std::mutex mutex_;
    std::array<ControlIoValue, kIoCount> di_cache_;
    std::array<ControlIoValue, kIoCount> do_cache_;
    std::atomic_bool running_;
};
