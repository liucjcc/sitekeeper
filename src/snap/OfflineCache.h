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
    /**
     * @brief 打开（或创建）缓存目录并扫描已有文件重建内存索引。
     * @param[in]  dir        缓存目录路径。
     * @param[in]  max_frames 最多保留帧数，超出时丢弃最旧帧。
     * @param[out] error      失败原因。
     * @return 成功返回 true。
     */
    bool open(const std::string& dir, size_t max_frames, std::string& error);

    /**
     * @brief 关闭缓存，释放文件与内存索引。
     */
    void close();

    /**
     * @brief 追加一帧到缓存并落盘。
     * @param[in] frame 待缓存帧。
     * @return 成功返回 true。
     */
    bool push(const AcquisitionFrame& frame);

    /**
     * @brief 读取最早一帧但不删除。
     * @param[out] frame 输出帧。
     * @return 成功返回 true；缓存为空返回 false。
     */
    bool peek(AcquisitionFrame& frame) const;

    /**
     * @brief 删除最早一帧（补传成功后调用）。
     * @return 成功返回 true。
     */
    bool pop();

    /**
     * @brief 当前缓存帧数。
     */
    size_t size() const;

private:
    std::string file_path_;
    size_t max_frames_ = 0;
    std::deque<AcquisitionFrame> frames_;           // 内存索引，启动时扫描文件重建
};
