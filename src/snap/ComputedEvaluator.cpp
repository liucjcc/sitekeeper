#include "snap/ComputedEvaluator.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#include "bus/Formula.h"
#include "snap/SnapshotStore.h"
#include "tag/TagCompiler.h"

void evaluate_computed(const CompiledTags& tags, SnapshotStore& snap) {
    if (tags.computed.empty()) return;

    const std::vector<PointValue> values = snap.all();
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    AcquisitionFrame frame;
    frame.seq = snap.seq();
    frame.ts_ms = now_ms;
    frame.points.resize(tags.total_points());

    for (const auto& def : tags.computed) {
        PointValue point;
        bool inputs_good = true;
        std::vector<FormulaVar> vars;
        vars.reserve(def.input_ids.size());
        for (std::size_t i = 0; i < def.input_ids.size(); ++i) {
            const uint32_t input_id = def.input_ids[i];
            if (input_id >= values.size() || values[input_id].quality != Quality::Good) {
                inputs_good = false;
                break;
            }
            FormulaVar var;
            var.name = def.formula->inputs[i].first;
            var.value = values[input_id].value;
            vars.push_back(var);
        }

        double result = 0.0;
        if (inputs_good && eval_formula(def.formula->expression, vars, result) &&
            std::isfinite(result)) {
            point.value = result;
            point.raw = result;   // 计算点位没有寄存器原始值，raw 同 value
            point.quality = Quality::Good;
        } else {
            point.value = 0.0;
            point.raw = 0.0;
            point.quality = Quality::Bad;
        }
        point.ts_ms = now_ms;
        frame.points[def.id] = point;
    }
    snap.apply(frame);
}
