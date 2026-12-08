#pragma once

#include <cstdint>
#include <string>
#include <vector>

// 控制部分的静态配置：控制专用串口 + DO/DI 从站（默认 8 路，model 选择型号）。
// 与采集配置（ModbusConfig）互不依赖。

struct DOChannelConfig {
    uint8_t     do_no = 0;
    std::string name;                       // 英文标识
    std::string label;                      // 中文显示名（可空）
    std::string power_on = "off";           // 上电恢复：off(断开) / on(闭合) / last(断电前状态)
    bool        nc = false;                 // 常闭接线：true = 逻辑开对应线圈断开（物理 = 逻辑 XOR nc，ControlLoop 统一换算）
    std::string on_text;                    // 值 1 的显示文本（status."1"，可空）
    std::string off_text;                   // 值 0 的显示文本（status."0"，可空）
    int         confirm_di = -1;            // 对应反馈 DI（confirm.di）；-1 = 无反馈
    int         confirm_value = 1;          // DO 开（target=1）时的期望反馈值（confirm.status：on=1/off=0）；关取其反
    int         confirm_timeout_ms = 5000;  // 反馈超时窗口
};

struct DIChannelConfig {
    uint8_t     di_no = 0;
    std::string name;                       // 英文标识
    std::string label;                      // 中文显示名（可空）
    std::string on_text;                    // 值 1 的显示文本（status."1"，可空）
    std::string off_text;                   // 值 0 的显示文本（status."0"，可空）
};

struct ControlConfig {
    std::string model;                          // 模块型号；空 = 默认 8 路，ZQWL-IO-CN1R4 = 4 路
    std::string port_label;
    std::string port_name;
    std::string port_settings;
    int         slave_id = -1;                  // -1 = 继承全局默认
    int         do_start_addr = 0;              // 逻辑 do_no 对应的线圈起始地址
    int         di_start_addr = 0;              // 逻辑 di_no 对应的离散输入起始地址
    int         di_poll_interval_ms = 1000;     // DI 常态轮询周期
    int         confirm_poll_interval_ms = 150; // 等待反馈时的提速周期
    int         manual_override_ms = 600000;    // 人工命令优先窗口；0 = 关闭
    std::vector<DOChannelConfig> do_channels;
    std::vector<DIChannelConfig> di_channels;
};
