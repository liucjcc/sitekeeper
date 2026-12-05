#pragma once

#include <cstdint>
#include <vector>

#include "common/Types.h"

// 单个点位的运行值：raw 与工程值分离，便于排查。
// 索引方式固定为 points[TagDef::id]，不重复存 tag_id。
struct PointValue {
    double  value   = 0.0;          // 工程值 = transform(raw)
    double  raw     = 0.0;          // 原始寄存器值
    int64_t ts_ms   = 0;            // 采集时间（epoch 毫秒）
    Quality quality = Quality::Bad; // 默认 Bad，采集成功才置 Good
};

// 一轮采集的成品：快照、告警、断网缓存都只消费它。
struct AcquisitionFrame {
    uint32_t seq = 0;               // 周期序号，自增
    int64_t  ts_ms = 0;             // 本帧完成时间
    std::vector<PointValue> points; // 下标 = TagDef::id
};
