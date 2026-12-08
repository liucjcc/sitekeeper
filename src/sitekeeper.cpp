// sitekeeper.cpp: 定义应用程序的入口点。
//

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#include "app/AppManager.h"
#include "control/ControlTypes.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

volatile std::sig_atomic_t g_stop = 0;

void on_exit_signal(int) {
    g_stop = 1;
}

bool file_readable(const std::string& path) {
    std::ifstream in(path.c_str());
    return in.is_open();
}

bool is_absolute_path(const std::string& path) {
#ifdef _WIN32
    if (path.size() >= 2 && path[1] == ':') return true;
    if (!path.empty() && (path[0] == '\\' || path[0] == '/')) return true;
    return false;
#else
    return !path.empty() && path[0] == '/';
#endif
}

std::string executable_dir() {
#ifdef _WIN32
    char buf[MAX_PATH] = {0};
    const DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return std::string();
    const std::string path(buf, len);
#else
    char buf[4096] = {0};
    const ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len <= 0) return std::string();
    const std::string path(buf, static_cast<std::size_t>(len));
#endif
    const std::size_t pos = path.find_last_of("\\/");
    if (pos == std::string::npos) return std::string();
    return path.substr(0, pos);
}

std::string resolve_config_path(const std::string& requested) {
    if (file_readable(requested)) return requested;
    if (is_absolute_path(requested)) return std::string();

    std::string dir = executable_dir();
    for (int depth = 0; depth < 8 && !dir.empty(); ++depth) {
        std::string candidate = dir;
        if (candidate.back() != '/' && candidate.back() != '\\') candidate += '/';
        candidate += requested;
        if (file_readable(candidate)) return candidate;

        const std::size_t pos = dir.find_last_of("\\/");
        if (pos == std::string::npos) break;
        const std::string parent = (pos == 0) ? std::string("/") : dir.substr(0, pos);
        if (parent == dir) break;
        dir = parent;
    }
    return std::string();
}

} // namespace

// 用法: sitekeeper [配置文件] [do_no] [0|1]
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const std::string requested = argc > 1 ? argv[1] : "config/modbus_config_demo.json";
    const std::string config_path = resolve_config_path(requested);
    if (config_path.empty()) {
        std::cout << "找不到配置文件: " << requested
                  << "（已尝试当前目录及可执行文件上级目录）\n";
        return 1;
    }
    const std::string app_requested = "config/app_config.json";
    const std::string app_config_path = resolve_config_path(app_requested);
    if (app_config_path.empty()) {
        std::cout << "找不到应用配置文件: " << app_requested
                  << "（已尝试当前目录及可执行文件上级目录）\n";
        return 1;
    }

    std::signal(SIGINT, on_exit_signal);
#ifdef SIGTERM
    std::signal(SIGTERM, on_exit_signal);
#endif

    AppManager app;
    std::string error;
    if (!app.start(config_path, app_config_path, error)) {
        std::cout << "启动失败: " << error << "\n";
        return 1;
    }

    if (argc >= 4) {
        ControlRequest request;
        request.cmd_id = 1;
        request.do_no = static_cast<uint8_t>(std::atoi(argv[2]));
        request.target = std::atoi(argv[3]) != 0;
        const ControlResult result = app.control().execute(request);
        std::cout << "控制 DO" << static_cast<int>(request.do_no)
                  << " -> " << (request.target ? 1 : 0)
                  << ": ok=" << (result.ok ? 1 : 0)
                  << " actual_di=" << result.actual_di
                  << " err=" << static_cast<int>(result.err_code) << "\n";
    }

    std::cout << "运行中，Ctrl+C 退出\n";
    while (!g_stop) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (g_stop) break;
        app.print_snapshot();
        app.print_control();
    }
    app.stop();
    std::cout << "done\n";
    return 0;
}
