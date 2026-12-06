#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

#include "snap/PointValue.h"

// 最新值快照：全局唯一实例。采集线程 apply()，上传/HMI 线程读取。
class SnapshotStore
{
public:
    /**
     * @brief 把一帧合并到最新值表。
     *
     * 只复制 ts_ms != 0 的点位，因此单端口的部分帧覆盖时不会抹掉其他端口的值。
     *
     * @param[in] frame 采集帧，尺寸须与当前快照一致（下标 = TagDef::id）。
     */
    void apply(const AcquisitionFrame& frame);

    /**
     * @brief 读取单个点位的最新值。
     * @param[in] tag_id 点位 id。
     * @return 最新值；越界返回默认 Bad 值。
     */
    PointValue get(uint32_t tag_id) const;

    /**
     * @brief 全量拷贝当前快照。
     * @return 点位数组副本，供打包上传。
     */
    std::vector<PointValue> all() const;

    /**
     * @brief 最近一次 apply 的帧序号。
     */
    uint32_t seq() const;

    /**
     * @brief 最近一次 apply 的帧时间（epoch 毫秒）。
     */
    int64_t ts_ms() const;

private:
    mutable std::mutex mtx_;
    std::vector<PointValue> points_;             // 下标 = TagDef::id
    uint32_t seq_ = 0;
    int64_t ts_ms_ = 0;
};
