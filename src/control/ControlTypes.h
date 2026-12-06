#pragma once

#include <cstdint>

#include "common/Types.h"

// 控制部分的运行期数据：DO/DI 状态 + 命令请求/结果。
// 只有值+质量+时间，不包括执行机制。

struct ControlIoValue {                 // DO/DI 共用
    bool    value   = false;
    Quality quality = Quality::Bad;
    int64_t ts_ms   = 0;
};

struct ControlRequest {                 // 平台 -> 控制
    uint64_t cmd_id = 0;
    uint8_t  do_no  = 0;
    bool     target = false;            // true = 开/合闸
};

enum class ControlError : int {
    None = 0,
    NotRunning = 1,
    NoChannel = 2,
    DoWriteFailed = 3,
    DiReadFailed = 4,
    ConfirmTimeout = 5
};

struct ControlResult {                  // 控制 -> 平台
    uint64_t      cmd_id    = 0;
    bool          ok        = false;    // DO 写成功 && (无反馈 || DI 到位)
    int           actual_di = -1;       // 失败时回报实际反馈值
    ControlError  err_code  = ControlError::None;
};
