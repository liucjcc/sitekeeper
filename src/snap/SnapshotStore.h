#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

#include "snap/PointValue.h"

// 最新值快照：全局唯一实例。采集线程 apply()，上传/HMI 线程读取。
class SnapshotStore
{
public:
    void apply(const AcquisitionFrame& frame);   // 整帧合并到最新值表
    PointValue get(uint32_t tag_id) const;       // 越界返回 Bad 默认值
    std::vector<PointValue> all() const;         // 全量拷贝，供打包上传
    uint32_t seq() const;
    int64_t ts_ms() const;

private:
    mutable std::mutex mtx_;
    std::vector<PointValue> points_;             // 下标 = TagDef::id
    uint32_t seq_ = 0;
    int64_t ts_ms_ = 0;
};
