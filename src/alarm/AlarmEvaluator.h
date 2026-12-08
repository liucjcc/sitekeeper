#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "snap/PointValue.h"
#include "tag/ModbusConfig.h"
#include "tag/TagCompiler.h"

// 报警评估：按根级 alarm 规则逐条评估全局快照值。
// 监控对象为快照点位（整寄存器点 / 位点位 / 计算点），一条规则一个状态，
// 同一点位可被多条规则监控（如 max 与 min 各一条）。
// 阈值规则：max → value>max 报 High，min → value<min 报 Low；
// 位状态规则：监控电平 1 → 报 High，电平 0 → 报 Low（电平不满足即恢复）。
// 延时确认（规则 delay 秒，0 = 立即）：条件须持续满足满 delay 才置等级并回调；
// 期间条件恢复则重新计时；恢复不受延时影响，立即生效。
// 坏点（非 Good）冻结当前等级并重置未确认计时；仅在等级变化时回调，不重复上报。
// start() 解析规则 tag 名 → 点位 id；evaluate()/active()/set_callback() 线程安全。

enum class AlarmLevel : uint8_t {
    None = 0,    // 正常
    Low  = 1,    // 低告警（min 越限 / 位状态=0）
    High = 2     // 高告警（max 越限 / 位状态=1）
};

struct AlarmState {
    uint32_t   rule_index = 0;          // 规则下标（= ModbusConfig::alarm_rules()）
    uint32_t   tag_id = 0;              // 监控点位 id（采集点或计算点）
    AlarmLevel level  = AlarmLevel::None;
    double     value  = 0.0;            // 最近一次 Good 值
    int64_t    ts_ms  = 0;              // 该 Good 值的时间戳
};

class AlarmEvaluator
{
public:
    using AlarmCallback = std::function<void(const AlarmState&)>;

    AlarmEvaluator() = default;

    /**
     * @brief 解析配置中的报警规则（跳过 enable=false），建立规则 → 点位 id 映射。
     * @param[in]  config 已加载的配置，须存活到本对象销毁（规则指针引用其内部）。
     * @param[in]  tags   编译点表（含计算点），用于 tag 名解析。
     * @param[out] error  失败原因（点位不存在、status 条件未引用位点位等）。
     * @return 成功返回 true。
     */
    bool start(const ModbusConfig& config, const CompiledTags& tags, std::string& error);

    /**
     * @brief 用一次全局快照值评估全部规则，等级变化时触发回调。
     * @param[in] values 快照值数组，下标 = 点位 id；数组可短于规则引用的 id
     *                   （尚未采集到的点跳过）。
     */
    void evaluate(const std::vector<PointValue>& values);

    /**
     * @brief 获取当前处于告警的规则状态。
     * @return 告警列表（None 级不包含）。
     */
    std::vector<AlarmState> active() const;

    /**
     * @brief 设置告警变化回调（在 evaluate() 内锁外调用）。
     */
    void set_callback(AlarmCallback cb);

private:
    struct Rule {
        const AlarmRuleConfig* cfg = nullptr;   // 指向 config 内的规则
        uint32_t               tag_id = 0;
        AlarmLevel             pending_level = AlarmLevel::None;  // 延时确认中的目标等级
        std::chrono::steady_clock::time_point pending_since;      // 条件开始持续满足的时刻
    };

    std::vector<Rule>       rules_;     // 顺序 = enable 规则顺序
    std::vector<AlarmState> states_;    // 与 rules_ 同序
    AlarmCallback           callback_;
    mutable std::mutex      mutex_;
};
