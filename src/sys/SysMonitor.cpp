#include "sys/SysMonitor.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/statvfs.h>
#endif

namespace {

const int kCpuSampleMs = 200;           // CPU 差分采样窗口

double percent(uint64_t part, uint64_t total) {
    if (total == 0) return 0.0;
    double pct = static_cast<double>(part) * 100.0 / static_cast<double>(total);
    if (pct < 0.0) return 0.0;
    if (pct > 100.0) return 100.0;
    return pct;
}

#ifdef _WIN32

struct CpuSample {
    uint64_t idle = 0;
    uint64_t kernel = 0;                // 含 idle
    uint64_t user = 0;
};

bool sample_cpu(std::vector<CpuSample>& out, std::string& error) {
    FILETIME idle_ft, kernel_ft, user_ft;
    if (!GetSystemTimes(&idle_ft, &kernel_ft, &user_ft)) {
        error = "GetSystemTimes 失败";
        return false;
    }
    auto to64 = [](const FILETIME& ft) {
        return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    CpuSample s;
    s.idle = to64(idle_ft);
    s.kernel = to64(kernel_ft);
    s.user = to64(user_ft);
    out.assign(1, s);
    return true;
}

#else

struct CpuSample {
    uint64_t idle = 0;                  // idle + iowait
    uint64_t total = 0;
};

bool sample_cpu(std::vector<CpuSample>& out, std::string& error) {
    std::ifstream file("/proc/stat");
    if (!file.is_open()) {
        error = "无法读取 /proc/stat";
        return false;
    }
    out.clear();
    std::string line;
    while (std::getline(file, line)) {
        if (line.compare(0, 3, "cpu") != 0) break;  // 仅首部 cpu 行
        std::istringstream in(line);
        std::string name;
        in >> name;
        uint64_t f[8] = {0};            // user nice system idle iowait irq softirq steal
        std::size_t n = 0;
        uint64_t value = 0;
        while (n < 8 && (in >> value)) f[n++] = value;
        if (n < 4) continue;
        CpuSample s;
        s.idle = f[3] + f[4];
        s.total = f[0] + f[1] + f[2] + f[3] + f[4] + f[5] + f[6] + f[7];
        out.push_back(s);
    }
    if (out.empty()) {
        error = "/proc/stat 解析失败";
        return false;
    }
    return true;
}

#endif

bool read_meminfo(SysStatus& out, std::string& error) {
#ifdef _WIN32
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) {
        error = "GlobalMemoryStatusEx 失败";
        return false;
    }
    out.mem_total_kb = ms.ullTotalPhys / 1024;
    out.mem_avail_kb = ms.ullAvailPhys / 1024;
#else
    std::ifstream file("/proc/meminfo");
    if (!file.is_open()) {
        error = "无法读取 /proc/meminfo";
        return false;
    }
    uint64_t total = 0, avail = 0, free_kb = 0, buffers = 0, cached = 0;
    bool has_avail = false;
    std::string key, unit;
    uint64_t value = 0;
    while (file >> key >> value >> unit) {
        if (key == "MemTotal:") total = value;
        else if (key == "MemAvailable:") { avail = value; has_avail = true; }
        else if (key == "MemFree:") free_kb = value;
        else if (key == "Buffers:") buffers = value;
        else if (key == "Cached:") cached = value;
    }
    if (!has_avail) avail = free_kb + buffers + cached;
    out.mem_total_kb = total;
    out.mem_avail_kb = avail;
#endif
    return true;
}

bool read_disk(SysStatus& out, std::string& error) {
#ifdef _WIN32
    char cwd[MAX_PATH];
    if (!GetCurrentDirectoryA(MAX_PATH, cwd)) {
        error = "GetCurrentDirectory 失败";
        return false;
    }
    char root[4] = {cwd[0], ':', '\\', '\0'};
    ULARGE_INTEGER free_avail, total_bytes, total_free;
    if (!GetDiskFreeSpaceExA(root, &free_avail, &total_bytes, &total_free)) {
        error = "GetDiskFreeSpaceEx 失败";
        return false;
    }
    out.disk_total_kb = total_bytes.QuadPart / 1024;
    out.disk_free_kb = free_avail.QuadPart / 1024;
    out.disk_path = root;
#else
    const char* targets[] = {"/overlay", "/"};
    struct statvfs vfs;
    const char* chosen = nullptr;
    for (const char* t : targets) {
        if (statvfs(t, &vfs) == 0) { chosen = t; break; }
    }
    if (!chosen) {
        error = "statvfs 失败";
        return false;
    }
    const uint64_t frsize = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
    out.disk_total_kb = static_cast<uint64_t>(vfs.f_blocks) * frsize / 1024;
    out.disk_free_kb = static_cast<uint64_t>(vfs.f_bavail) * frsize / 1024;
    out.disk_path = chosen;
#endif
    return true;
}

} // namespace

bool read_sys_status(SysStatus& out, std::string& error) {
    error.clear();

    // CPU：两次采样差分
    std::vector<CpuSample> first;
    if (!sample_cpu(first, error)) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(kCpuSampleMs));
    std::vector<CpuSample> second;
    if (!sample_cpu(second, error)) return false;
    if (first.size() != second.size()) {
        error = "CPU 采样数量变化";
        return false;
    }

#ifdef _WIN32
    {
        const CpuSample& a = first[0];
        const CpuSample& b = second[0];
        const uint64_t d_idle = b.idle - a.idle;
        const uint64_t d_total = (b.kernel - a.kernel) + (b.user - a.user);
        out.cpu_percent = percent(d_total > d_idle ? d_total - d_idle : 0, d_total);
    }
#else
    {
        for (std::size_t i = 0; i < first.size(); ++i) {
            const uint64_t d_total = second[i].total - first[i].total;
            const uint64_t busy_a = first[i].total - first[i].idle;
            const uint64_t busy_b = second[i].total - second[i].idle;
            const uint64_t d_busy = busy_b >= busy_a ? busy_b - busy_a : 0;
            if (i == 0) out.cpu_percent = percent(d_busy, d_total);
            else out.cores.push_back(percent(d_busy, d_total));
        }
    }
#endif

    if (!read_meminfo(out, error)) return false;
    if (!read_disk(out, error)) return false;

#ifdef _WIN32
    out.uptime_s = GetTickCount64() / 1000;
#else
    {
        std::ifstream file("/proc/loadavg");
        std::string rt;                 // "running/total"
        if (file >> out.load[0] >> out.load[1] >> out.load[2] >> rt) {
            const std::size_t pos = rt.find('/');
            if (pos != std::string::npos) out.procs = std::atoi(rt.c_str() + pos + 1);
        }
    }
    {
        std::ifstream file("/proc/uptime");
        double up = 0.0;
        if (file >> up) out.uptime_s = static_cast<uint64_t>(up);
    }
#endif
    return true;
}
