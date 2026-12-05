#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "snap/PointValue.h"
#include "tag/TagDef.h"

// 点位告警：只对 RegisterConfig 带上下限（has_limit）的点生效。
// 每帧 evaluate()，仅在等级变化时回调，不重复上报。

enum class AlarmLevel : uint8_t {
    None = 0,
    Low  = 1,
    High = 2
};

struct AlarmState {
    uint32_t   tag_id = 0;
    AlarmLevel level  = AlarmLevel::None;
    double     value  = 0.0;
    int64_t    ts_ms  = 0;
};

class AlarmEvaluator
{
public:
    using AlarmCallback = std::function<void(const AlarmState&)>;

    explicit AlarmEvaluator(const TagTable& tags);

    void evaluate(const AcquisitionFrame& frame);   // Bad/Timeout 点不参与判断
    std::vector<AlarmState> active() const;         // 当前处于告警的点
    void set_callback(AlarmCallback cb);

private:
    const TagTable* tags_;
    AlarmCallback callback_;
    std::vector<AlarmState> states_;                // 下标 = TagDef::id
};
