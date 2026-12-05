#pragma once

#include <cstdint>
#include <deque>
#include <string>

#include "snap/PointValue.h"

// 断网缓存：上传失败时按帧落盘，恢复后按 FIFO 顺序补传。
// 单文件追加写（帧头 seq/ts/点数 + 值数组），重启后自动接续；超过容量丢最旧。
class OfflineCache
{
public:
    bool open(const std::string& dir, size_t max_frames, std::string& error);
    void close();

    bool push(const AcquisitionFrame& frame);       // 落盘一帧
    bool peek(AcquisitionFrame& frame) const;       // 读最早一帧（不删除）
    bool pop();                                     // 补传成功后删除
    size_t size() const;

private:
    std::string file_path_;
    size_t max_frames_ = 0;
    std::deque<AcquisitionFrame> frames_;           // 内存索引，启动时扫描文件重建
};
