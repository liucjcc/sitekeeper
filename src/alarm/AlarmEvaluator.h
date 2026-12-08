#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "snap/PointValue.h"
#include "tag/TagDef.h"

// 点位告警：阈值（limit）与单位状态（alarm）两类，均只对整寄存器点生效。
// 位状态报警按原始寄存器值的指定位做边沿检测：high=变1报警，low=变0报警，
// both=变1 报 High / 变0 报 Low；首次采样只建基线。
// 由 AlarmService 周期拉取全局快照值调用 evaluate()，仅在等级变化时回调，
// 不重复上报；Bad/Timeout 点冻结当前等级。
// evaluate()/active()/set_callback() 线程安全。

enum class AlarmLevel : uint8_t {
    None = 0,    // 正常
    Low  = 1,    // 低于下限
    High = 2     // 高于上限
};

struct AlarmState {
    uint32_t   tag_id = 0;              // 点位 id（TagDef::id）
    AlarmLevel level  = AlarmLevel::None;
    double     value  = 0.0;            // 最近一次 Good 值
    int64_t    ts_ms  = 0;              // 该 Good 值的时间戳
};

class AlarmEvaluator
{
public:
    using AlarmCallback = std::function<void(const AlarmState&)>;

    /**
     * @brief 构造告警评估器。
     * @param[in] tags 编译后的点表；只保存引用，生命周期须长于本对象。
     */
    explicit AlarmEvaluator(const TagTable& tags);

    /**
     * @brief 用一次全局快照值评估全部点位，等级变化时触发回调。
     * @param[in] values 快照值数组，下标 = TagDef::id；数组可短于点表
     *                   （尚未采集到的点跳过）。
     */
    void evaluate(const std::vector<PointValue>& values);

    /**
     * @brief 获取当前处于告警的点位。
     * @return 告警点位列表（None 级不包含）。
     */
    std::vector<AlarmState> active() const;

    /**
     * @brief 设置告警变化回调。
     * @param[in] cb 回调函数，在 evaluate() 内同步触发（锁外调用）。
     */
    void set_callback(AlarmCallback cb);

private:
    const TagTable* tags_;
    AlarmCallback callback_;
    std::vector<AlarmState> states_;    // 下标 = TagDef::id
    std::vector<int8_t> bit_states_;    // 位报警上一位值；-1 = 尚未建立基线
    mutable std::mutex mutex_;
};
