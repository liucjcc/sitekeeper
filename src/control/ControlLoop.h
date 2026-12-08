#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

#include "bus/ModbusClient.h"
#include "control/ControlConfig.h"
#include "control/ControlTypes.h"

// 控制回路：专用串口上的 DO / DI 继电器模块（逻辑 8 路视图，按 model 分支设备读写）。
// 不持有线程：execute() 同步完成"写 DO + 等 DI 反馈"，
// poll_di()/poll_do() 由外部调度周期调用，用于平时刷新 DI / DO 缓存。
class ControlLoop
{
public:
    static const int kIoCount = 8;

    /**
     * @brief 构造控制回路（未启动状态，缓存全部为 Bad）。
     */
    ControlLoop();

    /**
     * @brief 析构：若已启动则先停止并关闭连接。
     */
    ~ControlLoop();

    ControlLoop(const ControlLoop&) = delete;
    ControlLoop& operator=(const ControlLoop&) = delete;

    /**
     * @brief 保存配置、建立控制口连接并清空缓存。
     * @param[in]  config 控制配置（slave_id 必填）。
     * @param[out] error  失败原因。
     * @return 成功返回 true。
     */
    bool start(const ControlConfig& config, std::string& error);

    /**
     * @brief 停止控制回路并关闭连接（可重复调用）。
     */
    void stop();

    /**
     * @brief 是否正在运行。
     */
    bool running() const { return running_; }

    /**
     * @brief 同步执行一条控制命令：写 DO 并等待 DI 反馈。
     *
     * 持总线锁执行，最长阻塞 confirm_timeout_ms；通讯线程禁止直接调用，
     * 须经命令队列异步投递。缓存读取接口（di/do_state/logical_do/位图）
     * 只持缓存锁，确认期间不被阻塞。
     *
     * @param[in] request 命令请求。
     * @return 执行结果（含错误码与最后读到的反馈值）。
     */
    ControlResult execute(const ControlRequest& request);

    /**
     * @brief 设置 DO 状态落盘路径（power_on="last" 上电恢复用）；空 = 不落盘。
     * @param[in] path 状态文件路径（每行 do_no=value）。
     */
    void set_state_path(const std::string& path);

    /**
     * @brief 轮询一次 DI 并刷新缓存（功能码 02，设备侧默认 8 路）。
     */
    void poll_di();

    /**
     * @brief 轮询一次 DO 并刷新缓存（功能码 01，型号分支 4/8 路）。
     */
    void poll_do();

    /**
     * @brief 读取一个 DI 缓存值。
     * @param[in] di_no 逻辑通道号 0..7。
     * @return 缓存值；越界返回默认 Bad 值。
     */
    ControlIoValue di(uint8_t di_no) const;

    /**
     * @brief 读取一个 DO 缓存值（物理线圈原值）。
     * @param[in] do_no 逻辑通道号 0..7。
     * @return 缓存值；越界返回默认 Bad 值。
     */
    ControlIoValue do_state(uint8_t do_no) const;

    /**
     * @brief 读取一个 DO 逻辑态（设备开/关 = 物理值 XOR nc）。
     * @param[in] do_no 逻辑通道号 0..7。
     * @return 逻辑值；越界返回默认 Bad 值。
     */
    ControlIoValue logical_do(uint8_t do_no) const;

    /**
     * @brief 人工优先窗口截止时间（epoch ms；0 = 无窗口或已过期）。
     */
    int64_t manual_override_until(uint8_t do_no) const;

    /**
     * @brief 清除人工优先窗口（允许联动立即恢复纠偏）。
     */
    void clear_manual_override(uint8_t do_no);

    /**
     * @brief 8 路 DI 位图（bit n = 通道 n），用于上报平台实时显示。
     */
    uint16_t di_mask() const;

    /**
     * @brief 8 路 DO 逻辑位图（bit n = 通道 n，已按 nc 换算）。
     */
    uint16_t do_mask() const;

private:
    /**
     * @brief 按通道 power_on 策略恢复上电 DO 状态（start() 内持锁调用，写失败跳过）。
     */
    void apply_power_on();

    /**
     * @brief 保存当前 DO 缓存到状态文件（持锁调用）。
     */
    void save_state() const;

    /**
     * @brief 读取状态文件中的 DO 逻辑值（持锁调用）。
     *        首行 "v2" 表示逻辑态；旧格式无标记，按物理态换算。
     * @param[out] values 8 路逻辑值（缺失/损坏的行按 false 处理）。
     * @return 读到任意一路返回 true。
     */
    bool load_state(std::array<bool, kIoCount>& values) const;

    /**
     * @brief 按逻辑通道号查找 DO 配置。
     * @param[in] do_no 逻辑通道号。
     * @return 命中返回指针；未配置返回 nullptr。
     */
    const DOChannelConfig* find_do(uint8_t do_no) const;

    /**
     * @brief 通道常闭配置（未配置返回 false）。
     */
    bool channel_nc(uint8_t do_no) const;

    /**
     * @brief 按 port_settings 建立 RTU 或 TCP 连接。
     * @param[out] error 失败原因。
     * @return 成功返回 true。
     */
    bool open_client(std::string& error);

    /**
     * @brief 按型号读取离散输入（功能码 02）：默认 8 路，ZQWL-IO-CN1R4 读 4 路。
     * @param[out] bits 8 字节位缓冲（未读到的位保持 0）。
     * @return 成功返回 true。
     */
    bool read_di_block(uint8_t* bits);

    /**
     * @brief 按型号读取线圈状态（功能码 01）：默认 8 路，ZQWL-IO-CN1R4 读 4 路。
     * @param[out] bits 8 字节位缓冲（未读到的位保持 0）。
     * @return 成功返回 true。
     */
    bool read_do_block(uint8_t* bits);

    /**
     * @brief 按型号写单个继电器线圈（功能码 05）。
     * @param[in] do_no 逻辑通道号。
     * @param[in] value 目标值。
     * @return 成功返回 true；型号不支持该通道时输出调试信息并返回 false。
     */
    bool write_do(uint8_t do_no, bool value);

    /**
     * @brief 写后回读单个线圈，用于写校验（功能码 01）。
     * @param[in]  do_no 逻辑通道号。
     * @param[out] value 回读值。
     * @return 读取成功返回 true。
     */
    bool read_do_bit(uint8_t do_no, bool& value);

    /**
     * @brief 当前型号实际存在的 IO 通道数（ZQWL-IO-CN1R4 为 4，其余 8）。
     */
    int io_count() const;

    /**
     * @brief 读失败时把 DI 缓存质量置为 Timeout（值保留，已为 Bad 的不变）。
     */
    void mark_di_timeout();

    /**
     * @brief 读失败时把 DO 缓存质量置为 Timeout（值保留，已为 Bad 的不变）。
     */
    void mark_do_timeout();

    /**
     * @brief 总线操作失败：DI/DO 置 Timeout，首次中断打印一次，并按 5s 间隔限频重连。
     */
    void note_bus_failure();

    /**
     * @brief 总线操作成功：中断状态恢复时打印一次恢复日志。
     */
    void note_bus_success();

    /**
     * @brief 读取单个 DI 位并顺带刷新整套 DI 缓存。
     * @param[in]  di_no 逻辑通道号 0..7。
     * @param[out] ok    本次读取是否成功。
     * @return 反馈值（0/1）；读取失败返回 -1。
     */
    int read_di_bit(int di_no, bool& ok);

    ControlConfig config_;
    ModbusClient client_;
    std::string state_path_;            // DO 状态落盘路径（空 = 不落盘）
    std::mutex bus_mutex_;              // 串行化总线事务（execute / 轮询 / 重连）
    mutable std::mutex cache_mutex_;    // 保护 config_/state_path_ 与 DI/DO 缓存（读者短持）
    std::array<ControlIoValue, kIoCount> di_cache_;
    std::array<ControlIoValue, kIoCount> do_cache_;
    std::array<std::atomic<int64_t>, kIoCount> override_until_;   // 人工优先窗口截止
    std::atomic_bool running_;
    bool link_down_ = false;            // 控制口通讯中断（bus_mutex_ 保护）
    int64_t last_reconnect_ms_ = 0;     // 上次重连尝试时刻（限频，bus_mutex_ 保护）
};
