#pragma once

#include <cstdint>
#include <string>
#include <vector>

// 系统资源快照（console `get sys` 使用）：CPU/内存/磁盘/负载/运行时长。
struct SysStatus {
    double              cpu_percent = 0.0;  // 总体 CPU 占用率（0~100，两次采样差分）
    std::vector<double> cores;              // 每核占用率；Windows 下为空
    uint64_t            mem_total_kb = 0;
    uint64_t            mem_avail_kb = 0;
    uint64_t            disk_total_kb = 0;
    uint64_t            disk_free_kb = 0;
    std::string         disk_path;          // 统计的挂载点 / 盘符
    double              load[3] = {0.0, 0.0, 0.0};
    uint64_t            uptime_s = 0;
    int                 procs = -1;         // 进程/线程总数；-1 = 平台不提供（Windows）
};

/**
 * @brief 读取一次系统资源快照（CPU 占用需约 200ms 采样窗口，会短暂阻塞调用线程）。
 * @param[out] out   快照结果。
 * @param[out] error 失败原因。
 * @return 成功返回 true。
 */
bool read_sys_status(SysStatus& out, std::string& error);
