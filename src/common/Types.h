#pragma once

#include <cstdint>

// 全系统共享的词汇表：只放采集、控制、快照、告警都要用的类型。
// 本文件不允许依赖任何业务模块。

// 数据质量码（OPC 三态）
enum class Quality : uint8_t {
    Good    = 0,    // 采集/读写成功，值可信
    Timeout = 1,    // 设备无响应
    Bad     = 2     // 校验失败 / 量程异常 / 尚未采集
};
