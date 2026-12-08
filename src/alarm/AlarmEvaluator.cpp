#include "alarm/AlarmEvaluator.h"

#include <algorithm>
#include <utility>

#include "tag/ModbusConfig.h"

AlarmEvaluator::AlarmEvaluator(const TagTable& tags)
    : tags_(&tags), states_(tags.tags.size()), bit_states_(tags.tags.size(), -1) {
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
            if (reg == nullptr) continue;
            const bool bit_alarm = reg->alarm.enable;
            if (!reg->has_limit && !bit_alarm) continue;
            // 位点位仅在承载本寄存器的位报警时参与评估（带 bits 的寄存器只有位点位）
            if (tag.bit_index >= 0 &&
                !(bit_alarm && tag.bit_index == reg->alarm.bit)) continue;

            const PointValue& point = values[i];
            if (point.quality != Quality::Good) continue;   // 坏点冻结告警状态

            AlarmState& state = states_[i];
            if (bit_alarm) {
                const int8_t bit = static_cast<int8_t>(
                    (static_cast<int64_t>(point.raw) >> reg->alarm.bit) & 1);
                int8_t& prev = bit_states_[i];
                if (prev < 0) {
                    prev = bit;                             // 首次采样只建基线
                    continue;
                }
                if (bit == prev) continue;
                prev = bit;
                const bool rising = bit != 0;
                AlarmLevel level = AlarmLevel::None;
                if (reg->alarm.edge == "both") {
                    level = rising ? AlarmLevel::High : AlarmLevel::Low;
                } else if (reg->alarm.edge == "low") {
                    level = rising ? AlarmLevel::None : AlarmLevel::Low;
                } else {                                    // high
                    level = rising ? AlarmLevel::High : AlarmLevel::None;
                }
                state.value = bit;
                state.ts_ms = point.ts_ms;
                if (level != state.level) {
                    state.level = level;
                    changed.push_back(state);
                }
                continue;
            }

            AlarmLevel level = AlarmLevel::None;
            if (point.value < reg->limit.min_limit) level = AlarmLevel::Low;
            else if (point.value > reg->limit.max_limit) level = AlarmLevel::High;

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
