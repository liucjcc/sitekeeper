#include "alarm/AlarmEvaluator.h"

#include <utility>

bool AlarmEvaluator::start(const ModbusConfig& config, const CompiledTags& tags,
                           std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    rules_.clear();
    states_.clear();

    const std::vector<AlarmRuleConfig>& cfgs = config.alarm_rules();
    for (std::size_t i = 0; i < cfgs.size(); ++i) {
        const AlarmRuleConfig& cfg = cfgs[i];
        if (!cfg.enable) continue;

        const auto it = tags.name_to_id.find(cfg.tag);
        if (it == tags.name_to_id.end()) {
            error = "报警规则 '" + display_name(cfg) + "': 点位不存在 '" + cfg.tag + "'";
            return false;
        }
        if (cfg.condition.type == AlarmCondition::Type::Status) {
            const TagDef* tag = tags.table.find(it->second);
            if (tag == nullptr || tag->bit_index < 0) {
                error = "报警规则 '" + display_name(cfg) +
                        "': status 条件须引用位点位名（reg.name.bit_name）";
                return false;
            }
        }

        Rule rule;
        rule.cfg = &cfg;
        rule.tag_id = it->second;

        AlarmState state;
        state.rule_index = static_cast<uint32_t>(i);
        state.tag_id = it->second;

        rules_.push_back(rule);
        states_.push_back(state);
    }
    return true;
}

void AlarmEvaluator::evaluate(const std::vector<PointValue>& values) {
    std::vector<AlarmState> changed;
    AlarmCallback callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callback = callback_;

        const auto now = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < rules_.size(); ++i) {
            Rule& rule = rules_[i];
            if (rule.tag_id >= values.size()) continue;
            const PointValue& point = values[rule.tag_id];
            if (point.quality != Quality::Good) {
                rule.pending_level = AlarmLevel::None;   // 坏点冻结等级，恢复后重新计时
                continue;
            }

            const AlarmCondition& cond = rule.cfg->condition;
            AlarmLevel level = AlarmLevel::None;
            if (cond.type == AlarmCondition::Type::Limit) {
                if (cond.has_max && point.value > cond.max_value) {
                    level = AlarmLevel::High;
                } else if (cond.has_min && point.value < cond.min_value) {
                    level = AlarmLevel::Low;
                }
            } else {
                const bool one = point.value != 0.0;
                if (cond.value == 1) {
                    if (one) level = AlarmLevel::High;
                } else {
                    if (!one) level = AlarmLevel::Low;
                }
            }

            AlarmState& state = states_[i];
            state.value = point.value;
            state.ts_ms = point.ts_ms;
            if (level == state.level) {
                rule.pending_level = AlarmLevel::None;
                continue;
            }

            // 恢复立即；等级切换先恢复旧告警，新告警重新走延时确认
            if (state.level != AlarmLevel::None) {
                state.level = AlarmLevel::None;
                changed.push_back(state);
            }
            if (level == AlarmLevel::None) {
                rule.pending_level = AlarmLevel::None;
                continue;
            }

            const int delay_s = rule.cfg->delay;
            if (delay_s <= 0) {
                rule.pending_level = AlarmLevel::None;
                state.level = level;
                changed.push_back(state);
                continue;
            }
            if (rule.pending_level != level) {
                rule.pending_level = level;
                rule.pending_since = now;
                continue;
            }
            const int64_t elapsed_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - rule.pending_since).count();
            if (elapsed_ms >= static_cast<int64_t>(delay_s) * 1000) {
                rule.pending_level = AlarmLevel::None;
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
