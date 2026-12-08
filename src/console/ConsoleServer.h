#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "control/ControlTypes.h"
#include "snap/PointValue.h"
#include "tag/ModbusConfig.h"
#include "tag/TagCompiler.h"

// 控制台：内置极简 TCP 行服务器（v1 单客户端、无密码，仅限可信内网）。
// PC 用 telnet 等工具连上后发送以 \r\n 结尾的文本命令：
//   get snap            返回全部点位最新值，按固定列宽对齐输出：
//                       "  <tagid> <name> <value> <unit> <port> <channel> <ts> <label>"，
//                       tagid/value/ts 右对齐，name/unit/port/channel/label 左对齐，
//                       label（中文显示名）固定为最后一列；中文按 2 列宽，
//                       等宽字体终端（如新宋体/SimSun）中列可直接对齐。
//   get sys             返回系统资源快照（CPU/内存/磁盘/运行时长/负载），
//                       CPU 占用需约 200ms 采样窗口。
//   ctl do=<0..7> <0|1> 控制 DO（逻辑语义，nc 自动换算）；先回 accepted，DI 确认后回 done
//   ctl release do=<0..7> 清除该路人工优先窗口，联动立即恢复纠偏
//   get config          下载当前配置文件：先回 "OK config <n>\r\n"，紧跟 n 字节原文
//   put config <n>      上传配置文件：命令后紧跟 n 字节原文；校验通过后
//                       备份为 .bak 并原子替换，回 OK saved；失败回 ERR 原因
//   help                命令列表
// 数据源全部注入：快照值、编译点表、控制执行器由 AppManager 接线；
// 命令在服务线程内顺序执行（ctl 会阻塞到 DI 确认超时，不影响采集）。
class ConsoleServer
{
public:
    using ValuesSource  = std::function<std::vector<PointValue>()>;
    using Executor      = std::function<ControlResult(const ControlRequest&)>;
    using OverrideClear = std::function<void(uint8_t)>;

    ConsoleServer() = default;

    /**
     * @brief 析构：关闭监听与当前连接。
     */
    ~ConsoleServer();

    ConsoleServer(const ConsoleServer&) = delete;
    ConsoleServer& operator=(const ConsoleServer&) = delete;

    /**
     * @brief 绑定端口并启动服务线程（accept → 服务单客户端 → 继续 accept）。
     * @param[in]  port        监听端口。
     * @param[in]  tags        编译点表，生命周期须长于本对象。
     * @param[in]  config      原始配置（取端口/通道/单位/label 等显示信息），
     *                         生命周期须长于本对象。
     * @param[in]  config_path 配置文件路径（get/put config 读写，内部拷贝保存）。
     * @param[in]  values      快照值提供者（通常包 SnapshotStore::all）。
     * @param[in]  executor    控制执行器；为空时 ctl 命令返回不可用。
     * @param[in]  override_clear 人工优先窗口清除（为空时 ctl release 不可用）。
     * @param[out] error       失败原因（端口被占用等）。
     * @return 成功返回 true。
     */
    bool start(int port, const CompiledTags& tags, const ModbusConfig& config,
               const std::string& config_path,
               ValuesSource values, Executor executor, OverrideClear override_clear,
               std::string& error);

    /**
     * @brief 关闭监听与当前连接并停止服务线程（可重复调用）。
     */
    void stop();

private:
    /**
     * @brief 服务线程主体：循环 accept 并服务单个客户端。
     */
    void serve_loop();

    /**
     * @brief 服务一个客户端：按 \r\n 分帧收命令，直到断开或 stop。
     * @param[in] client 客户端 socket。
     */
    void serve_client(std::intptr_t client);

    /**
     * @brief 解析并执行一行命令（help / get snap / ctl）。
     * @param[in] line   已去除行尾 \r 的命令文本。
     * @param[in] client 客户端 socket。
     */
    void handle_line(const std::string& line, std::intptr_t client);

    /**
     * @brief 处理 put config：从 buffer/连接读取 n 字节，校验后备份并替换配置文件。
     * @param[in] line   完整的 "put config <n>" 命令行。
     * @param[in] client 客户端 socket。
     * @param[in,out] buffer 服务线程的行缓冲（可能已含部分或全部上传内容）。
     */
    void handle_put_config(const std::string& line, std::intptr_t client,
                           std::string& buffer);

    /**
     * @brief 发送全部字节（循环补齐部分发送）。
     */
    void reply(std::intptr_t client, const std::string& text);

    const CompiledTags* tags_ = nullptr;
    const ModbusConfig* config_ = nullptr;
    std::string config_path_;
    ValuesSource values_;
    Executor executor_;
    OverrideClear override_clear_;
    std::thread thread_;
    std::intptr_t listen_fd_ = -1;
    std::atomic<std::intptr_t> client_fd_{-1};
    std::atomic_bool stop_{false};
    bool running_ = false;
    uint64_t next_cmd_id_ = 1;              // 仅服务线程使用
};
