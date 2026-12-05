// sitekeeper.cpp: 定义应用程序的入口点。
//

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "bus/AcquisitionEngine.h"
#include "tag/ModbusConfig.h"
#include "tag/TagCompiler.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

const char* quality_name(Quality quality) {
    switch (quality) {
        case Quality::Good: return "Good";
        case Quality::Timeout: return "Timeout";
        case Quality::Bad: return "Bad";
    }
    return "?";
}

} // namespace

// 用法: sitekeeper [配置文件] [运行秒数]
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const std::string config_path = argc > 1 ? argv[1] : "config/modbus_config_demo.json";
    const int seconds = argc > 2 ? std::atoi(argv[2]) : 5;

    ModbusConfig config;
    std::string error;
    if (!config.load_config(config_path, error)) {
        std::cout << "加载配置失败: " << error << "\n";
        return 1;
    }

    CompiledTags compiled;
    if (!compile_tags(config, compiled, error)) {
        std::cout << "编译点位失败: " << error << "\n";
        return 1;
    }

    std::cout << "配置: " << config_path << "\n"
              << "端口: " << config.ports().size()
              << "  点位: " << compiled.table.tags.size() << "\n";
    for (const auto& tag : compiled.table.tags) {
        std::cout << "  tag " << tag.id << " ch=" << tag.device_id
                  << " addr=" << tag.reg_addr;
        if (tag.bit_index >= 0) std::cout << " bit=" << static_cast<int>(tag.bit_index);
        std::cout << " " << tag.reg->name << " (" << tag.reg->unit << ")\n";
    }

    std::mutex print_mtx;
    std::vector<std::unique_ptr<AcquisitionEngine>> engines;

    for (const auto& port : config.ports()) {
        std::set<uint32_t> tag_ids;
        for (const auto& ch : port.channels) {
            const auto it = compiled.by_device.find(ch.id);
            if (it != compiled.by_device.end()) {
                tag_ids.insert(it->second.begin(), it->second.end());
            }
        }

        std::string err;
        std::unique_ptr<AcquisitionEngine> engine(new AcquisitionEngine());
        const bool ok = engine->start(
            port, compiled,
            [&print_mtx, &compiled, &port, tag_ids](const AcquisitionFrame& frame) {
                std::lock_guard<std::mutex> lock(print_mtx);
                std::cout << "[" << port.port_label << "] seq=" << frame.seq
                          << " ts=" << frame.ts_ms << "\n";
                for (uint32_t id : tag_ids) {
                    const TagDef& tag = compiled.table.tags[id];
                    const PointValue& value = frame.points[id];
                    std::cout << "    " << tag.reg->name;
                    if (tag.bit_index >= 0) std::cout << "#" << static_cast<int>(tag.bit_index);
                    std::cout << " = " << value.value
                              << " (raw " << value.raw << ", "
                              << quality_name(value.quality) << ")\n";
                }
            },
            err);
        if (!ok) {
            std::cout << "端口 " << port.port_label << " 启动失败: " << err << "\n";
            continue;
        }
        engines.push_back(std::move(engine));
    }

    if (engines.empty()) {
        std::cout << "没有可运行的采集端口\n";
        return 1;
    }

    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    for (auto& engine : engines) engine->stop();
    std::cout << "done\n";
    return 0;
}
