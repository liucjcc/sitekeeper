#pragma once

#include <string>

// 对外交互/平台配置（config/app_config.json）：device_id、console、api，mqtt 预留。
// 与 Modbus 设备配置分离：本文件随部署环境变化，modbus 配置随设备点表变化。

struct ConsoleConfig {
    bool enabled = false;            // 节存在且 enabled=true 才启动
    int  port = 9000;                // 监听端口
};

struct ApiConfig {
    bool        enabled = false;            // 节存在且 enabled=true 才启动
    int         port = 9100;                // 监听端口
    std::string token;                      // 访问令牌；空 = 免认证
    int         stream_interval_ms = 1000;  // SSE 推送周期（最小 200）
    int         max_clients = 2;            // SSE 最大并发客户端数
};

class AppConfig {
public:
    /**
     * @brief 加载并解析 app_config.json，完成校验。
     * @param[in]  filepath 配置文件路径。
     * @param[out] error    失败原因。
     * @return 成功返回 true。
     */
    bool load_config(const std::string& filepath, std::string& error);

    /**
     * @brief 设备标识（上报平台用）。
     */
    const std::string& device_id() const { return device_id_; }

    /**
     * @brief console 节配置（未配置时返回默认空对象）。
     */
    const ConsoleConfig& console() const { return console_; }

    /**
     * @brief 配置中 console 节存在且 enabled=true（启用即监听）。
     */
    bool has_console() const { return has_console_; }

    /**
     * @brief api 节配置（未配置时返回默认空对象）。
     */
    const ApiConfig& api() const { return api_; }

    /**
     * @brief 配置中 api 节存在且 enabled=true（启用即监听）。
     */
    bool has_api() const { return has_api_; }

private:
    /**
     * @brief 参数校验（加载时调用一次）。
     * @param[out] error 失败原因。
     * @return 合法返回 true。
     */
    bool validate(std::string& error) const;

    std::string device_id_;
    ConsoleConfig console_;
    bool has_console_ = false;
    ApiConfig api_;
    bool has_api_ = false;
};
