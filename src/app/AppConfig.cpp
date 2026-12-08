#include "app/AppConfig.h"

#include <fstream>

#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace {

bool read_json_file(const std::string& path, json& out, std::string& error) {
    std::ifstream in(path);
    if (!in.is_open()) {
        error = "无法打开应用配置文件: " + path;
        return false;
    }
    try {
        in >> out;
    } catch (const std::exception& e) {
        error = std::string("JSON 解析失败: ") + e.what();
        return false;
    }
    return true;
}

bool parse_console(const json& jc, ConsoleConfig& out, std::string& error) {
    if (!jc.is_object()) {
        error = "console 必须是对象";
        return false;
    }
    out.enabled = jc.value("enabled", false);
    out.port = jc.value("port", 9000);
    return true;
}

bool parse_api(const json& ja, ApiConfig& out, std::string& error) {
    if (!ja.is_object()) {
        error = "api 必须是对象";
        return false;
    }
    out.enabled = ja.value("enabled", false);
    out.port = ja.value("port", 9100);
    out.token = ja.value("token", std::string());
    out.stream_interval_ms = ja.value("stream_interval_ms", 1000);
    out.max_clients = ja.value("max_clients", 2);
    return true;
}

} // namespace

bool AppConfig::load_config(const std::string& filepath, std::string& error) {
    error.clear();
    device_id_.clear();
    console_ = ConsoleConfig();
    has_console_ = false;
    api_ = ApiConfig();
    has_api_ = false;

    json root;
    if (!read_json_file(filepath, root, error)) return false;

    try {
        if (!root.is_object()) {
            error = "app_config 根节点必须是对象";
            return false;
        }
        device_id_ = root.value("device_id", std::string());
        if (root.contains("console")) {
            if (!parse_console(root["console"], console_, error)) return false;
            has_console_ = console_.enabled;
        }
        if (root.contains("api")) {
            if (!parse_api(root["api"], api_, error)) return false;
            has_api_ = api_.enabled;
        }
        // mqtt 等对外节后续增加，未识别的键忽略
    } catch (const std::exception& e) {
        error = std::string("配置字段类型错误: ") + e.what();
        return false;
    }

    return validate(error);
}

bool AppConfig::validate(std::string& error) const {
    if (has_console_) {
        if (console_.port < 1 || console_.port > 65535) {
            error = "console: port 超出 1~65535 范围";
            return false;
        }
    }
    if (has_api_) {
        if (api_.port < 1 || api_.port > 65535) {
            error = "api: port 超出 1~65535 范围";
            return false;
        }
        if (api_.stream_interval_ms < 200) {
            error = "api: stream_interval_ms 不能小于 200";
            return false;
        }
        if (api_.max_clients < 1 || api_.max_clients > 64) {
            error = "api: max_clients 超出 1~64 范围";
            return false;
        }
    }
    return true;
}
