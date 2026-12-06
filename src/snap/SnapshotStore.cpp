#include "snap/SnapshotStore.h"

void SnapshotStore::apply(const AcquisitionFrame& frame) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (points_.size() < frame.points.size()) {
        points_.resize(frame.points.size());
    }
    // 只合并本帧实际覆盖的点位（ts 已打戳），避免一个端口清掉其它端口的最新值
    for (std::size_t i = 0; i < frame.points.size(); ++i) {
        if (frame.points[i].ts_ms != 0) {
            points_[i] = frame.points[i];
        }
    }
    seq_ = frame.seq;
    ts_ms_ = frame.ts_ms;
}

PointValue SnapshotStore::get(uint32_t tag_id) const {
    std::lock_guard<std::mutex> lock(mtx_);
    if (tag_id >= points_.size()) return PointValue{};
    return points_[tag_id];
}

std::vector<PointValue> SnapshotStore::all() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return points_;
}

uint32_t SnapshotStore::seq() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return seq_;
}

int64_t SnapshotStore::ts_ms() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return ts_ms_;
}
