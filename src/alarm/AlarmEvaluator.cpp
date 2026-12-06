#include "alarm/AlarmEvaluator.h"

#include <algorithm>
#include <utility>

#include "tag/ModbusConfig.h"

AlarmEvaluator::AlarmEvaluator(const TagTable& tags)
    : tags_(&tags), states_(tags.tags.size()) {
    for (std::size_t i = 0; i < states_.size(); ++i) {
        states_[i].tag_id = static_cast<uint32_t>(i);
    }
}

void AlarmEvaluator::evaluate(const std::vector<PointValue>& values) {
    std::vector<AlarmState> changed;
    AlarmCallback callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callback = callback_;

        const std::size_t count = std::min(values.size(), tags_->tags.size());
        for (std::size_t i = 0; i < count; ++i) {
            const TagDef& tag = tags_->tags[i];
            const RegisterConfig* reg = tag.reg;
            if (reg == nullptr || !reg->has_limit) continue;
            if (tag.bit_index >= 0) continue;               // 位点位不判限值

            const PointValue& point = values[i];
            if (point.quality != Quality::Good) continue;   // 坏点冻结告警状态

            AlarmLevel level = AlarmLevel::None;
            if (point.value < reg->limit.min_limit) level = AlarmLevel::Low;
            else if (point.value > reg->limit.max_limit) level = AlarmLevel::High;

            AlarmState& state = states_[i];
            state.value = point.value;
            state.ts_ms = point.ts_ms;
            if (level != state.level) {
                state.level = level;
                changed.push_back(state);
            }
        }
    }

    if (!callback) return;
    for (const AlarmState& state : changed) {
        callback(state);
    }
}

std::vector<AlarmState> AlarmEvaluator::active() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<AlarmState> out;
    out.reserve(states_.size());
    for (const AlarmState& state : states_) {
        if (state.level != AlarmLevel::None) out.push_back(state);
    }
    return out;
}

void AlarmEvaluator::set_callback(AlarmCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = std::move(cb);
}
