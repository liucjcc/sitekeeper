#include "console/ConsoleServer.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <utility>

#include "tag/ModbusConfig.h"
#include "sys/SysMonitor.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static const socket_t kInvalidSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static const socket_t kInvalidSocket = -1;
#endif

namespace {

const int kDoCount = 8;                 // 与控制回路一致

void close_socket(socket_t fd) {
#ifdef _WIN32
    closesocket(fd);
#else
    ::close(fd);
#endif
}

void shutdown_socket(socket_t fd) {
#ifdef _WIN32
    ::shutdown(fd, SD_BOTH);
#else
    ::shutdown(fd, SHUT_RDWR);
#endif
}

bool recv_would_block() {
#ifdef _WIN32
    const int code = WSAGetLastError();
    return code == WSAETIMEDOUT || code == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

const BitConfig* find_bit(const RegisterConfig& reg, int bit_index) {
    for (const auto& bit : reg.bits) {
        if (bit.bit == bit_index) return &bit;
    }
    return nullptr;
}

// 点位英文名：寄存器 name，位点再加 ".<位 name>"。
std::string tag_name(const TagDef& tag) {
    const RegisterConfig& reg = *tag.reg;
    if (tag.bit_index >= 0) {
        const BitConfig* bit = find_bit(reg, tag.bit_index);
        const std::string part = (bit && !bit->name.empty())
                                     ? bit->name
                                     : "#" + std::to_string(tag.bit_index);
        return reg.name + "." + part;
    }
    return reg.name;
}

// 点位中文显示名：寄存器 label（回退 name），位点再加 ".<位 label>"。
std::string tag_label(const TagDef& tag) {
    const RegisterConfig& reg = *tag.reg;
    if (tag.bit_index >= 0) {
        const BitConfig* bit = find_bit(reg, tag.bit_index);
        const std::string part = bit ? display_name(*bit)
                                     : "#" + std::to_string(tag.bit_index);
        return display_name(reg) + "." + part;
    }
    return display_name(reg);
}

std::string port_text(const ModbusConfig& cfg, const TagDef& tag) {
    const PortConfig* port = find_port(cfg, tag);
    if (!port) return "-";
    const std::string& text =
        port->port_label.empty() ? port->port_name : port->port_label;
    return text.empty() ? "-" : text;
}

std::string channel_text(const ModbusConfig& cfg, const TagDef& tag) {
    const ChannelConfig* ch = cfg.find_channel(tag.channel_id);
    if (!ch) return "-";
    const std::string& text = ch->name.empty() ? display_name(*ch) : ch->name;
    return text.empty() ? "-" : text;
}

int parse_int(const std::string& text) {
    std::istringstream in(text);
    int value = -1;
    in >> value;
    return in.fail() ? -1 : value;
}

// UTF-8 文本在等宽终端中的显示宽度：ASCII 计 1 列，非 ASCII（中文/全角）计 2 列。
std::size_t display_width(const std::string& text) {
    std::size_t width = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        char32_t codepoint = lead;
        if ((lead & 0xE0) == 0xC0) {
            length = 2;
            codepoint = lead & 0x1F;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            codepoint = lead & 0x0F;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            codepoint = lead & 0x07;
        }
        for (std::size_t k = 1; k < length && i + k < text.size(); ++k) {
            codepoint = (codepoint << 6) |
                        (static_cast<unsigned char>(text[i + k]) & 0x3F);
        }
        width += codepoint > 0x7F ? 2 : 1;
        i += length;
    }
    return width;
}

// 不用 std::max：Windows 头文件的 max 宏会破坏限定名写法。
void widen(std::size_t& width, const std::string& text) {
    const std::size_t current = display_width(text);
    if (current > width) width = current;
}

std::string pad_left(std::string text, std::size_t width) {
    const std::size_t current = display_width(text);
    if (current < width) text.insert(0, width - current, ' ');
    return text;
}

std::string pad_right(std::string text, std::size_t width) {
    const std::size_t current = display_width(text);
    if (current < width) text.append(width - current, ' ');
    return text;
}

} // namespace

ConsoleServer::~ConsoleServer() {
    stop();
}

bool ConsoleServer::start(int port, const CompiledTags& tags, const ModbusConfig& config,
                          const std::string& config_path,
                          ValuesSource values, Executor executor,
                          OverrideClear override_clear, std::string& error) {
    error.clear();
    if (running_) {
        error = "console 已在运行";
        return false;
    }
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        error = "console: WSAStartup 失败";
        return false;
    }
#endif

    const socket_t fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == kInvalidSocket) {
        error = "console: 创建监听 socket 失败";
#ifdef _WIN32
        WSACleanup();
#endif
        return false;
    }
    int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;      // 现场笔记本直连，监听所有网卡
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(fd, 1) != 0) {
        error = "console: 端口 " + std::to_string(port) + " 监听失败";
        close_socket(fd);
#ifdef _WIN32
        WSACleanup();
#endif
        return false;
    }

    tags_ = &tags;
    config_ = &config;
    config_path_ = config_path;
    values_ = std::move(values);
    executor_ = std::move(executor);
    override_clear_ = std::move(override_clear);
    listen_fd_ = static_cast<std::intptr_t>(fd);
    client_fd_ = -1;
    stop_ = false;
    running_ = true;
    thread_ = std::thread(&ConsoleServer::serve_loop, this);
    std::cout << "console: 监听 0.0.0.0:" << port << "（单客户端，无密码）\n";
    return true;
}

void ConsoleServer::stop() {
    if (!running_) return;
    stop_ = true;
    const socket_t listener = static_cast<socket_t>(listen_fd_);
    if (listener != kInvalidSocket) close_socket(listener);     // 唤醒 accept
    const std::intptr_t client = client_fd_.load();
    if (client != -1) shutdown_socket(static_cast<socket_t>(client));  // 唤醒 recv
    if (thread_.joinable()) thread_.join();
    listen_fd_ = -1;
    client_fd_ = -1;
#ifdef _WIN32
    WSACleanup();
#endif
    running_ = false;
}

void ConsoleServer::serve_loop() {
    while (!stop_) {
        const socket_t listener = static_cast<socket_t>(listen_fd_);
        const socket_t client = accept(listener, nullptr, nullptr);
        if (client == kInvalidSocket) break;    // stop 关闭了监听
        if (stop_) {
            close_socket(client);
            break;
        }
        client_fd_ = static_cast<std::intptr_t>(client);
        std::cout << "console: 客户端已连接\n";
        serve_client(static_cast<std::intptr_t>(client));
        client_fd_ = -1;
        close_socket(client);
        std::cout << "console: 客户端已断开\n";
    }
}

void ConsoleServer::serve_client(std::intptr_t client) {
    const socket_t fd = static_cast<socket_t>(client);
#ifdef _WIN32
    DWORD timeout = 1000;                   // 周期性检查 stop，防止 stop 卡在 recv
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
    timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

    std::string buffer;
    char chunk[512];
    while (!stop_) {
        const int received = recv(fd, chunk, sizeof(chunk), 0);
        if (received == 0) break;           // 对端关闭
        if (received < 0) {
            if (recv_would_block()) continue;
            break;
        }
        buffer.append(chunk, static_cast<std::size_t>(received));
        std::size_t pos = 0;
        while ((pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            buffer.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            if (line.compare(0, 11, "put config ") == 0) {
                // 上传内容为原始字节，不能按行解析，这里先吃掉负载
                handle_put_config(line, client, buffer);
                continue;
            }
            handle_line(line, client);
        }
        if (buffer.size() > 1024) {
            reply(client, "ERR line too long\r\n");
            buffer.clear();
        }
    }
}

void ConsoleServer::handle_line(const std::string& line, std::intptr_t client) {
    std::istringstream in(line);
    std::string command;
    in >> command;

    if (command == "help") {
        reply(client,
              "OK commands:\r\n"
              "  get snap            全部点位最新值\r\n"
              "  get control         control 配置（型号/端口/DO/DI）\r\n"
              "  get alarm           报警规则配置\r\n"
              "  get sys             系统资源（CPU/内存/磁盘/负载）\r\n"
              "  ctl do=<0..7> <0|1> 控制 DO（逻辑 on/off，nc 自动换算；确认后回 done）\r\n"
              "  ctl release do=<0..7> 清除人工优先窗口（联动立即恢复纠偏）\r\n"
              "  get config          下载配置文件（OK config <n> 后紧跟 n 字节原文）\r\n"
              "  put config <n>      上传配置文件（命令后紧跟 n 字节原文）\r\n"
              "  help                命令列表\r\n");
        return;
    }

    if (command == "get") {
        std::string what;
        in >> what;
        if (what == "config") {
            if (config_path_.empty()) {
                reply(client, "ERR 未配置配置文件路径\r\n");
                return;
            }
            std::ifstream file(config_path_.c_str(), std::ios::binary);
            if (!file.is_open()) {
                reply(client, "ERR 无法读取配置文件: " + config_path_ + "\r\n");
                return;
            }
            std::ostringstream content;
            content << file.rdbuf();
            const std::string body = content.str();
            reply(client, "OK config " + std::to_string(body.size()) + "\r\n" + body);
            return;
        }
        if (what == "sys") {
            SysStatus status;
            std::string error;
            if (!read_sys_status(status, error)) {
                reply(client, "ERR " + error + "\r\n");
                return;
            }
            std::ostringstream out;
            out.setf(std::ios::fixed);
            out.precision(1);
            out << "OK sys\r\n";
            out << "  cpu    " << status.cpu_percent << "%";
            for (std::size_t i = 0; i < status.cores.size(); ++i) {
                out << "  core" << i << ' ' << status.cores[i] << '%';
            }
            out << "\r\n";

            const double mem_used_mb =
                static_cast<double>(status.mem_total_kb - status.mem_avail_kb) / 1024.0;
            const double mem_total_mb = static_cast<double>(status.mem_total_kb) / 1024.0;
            const double mem_avail_mb = static_cast<double>(status.mem_avail_kb) / 1024.0;
            out << "  mem    " << mem_used_mb << '/' << mem_total_mb << " MB"
                << "  " << (mem_total_mb > 0.0 ? mem_used_mb * 100.0 / mem_total_mb : 0.0) << "%"
                << "  avail " << mem_avail_mb << " MB\r\n";

            const double disk_used_mb =
                static_cast<double>(status.disk_total_kb - status.disk_free_kb) / 1024.0;
            const double disk_total_mb = static_cast<double>(status.disk_total_kb) / 1024.0;
            out << "  disk   " << disk_used_mb << '/' << disk_total_mb << " MB"
                << "  " << (disk_total_mb > 0.0 ? disk_used_mb * 100.0 / disk_total_mb : 0.0) << "%"
                << "  " << status.disk_path << "\r\n";

            const uint64_t days = status.uptime_s / 86400;
            const uint64_t hours = status.uptime_s % 86400 / 3600;
            const uint64_t minutes = status.uptime_s % 3600 / 60;
            const uint64_t seconds = status.uptime_s % 60;
            char up[40];
            const unsigned long long h = static_cast<unsigned long long>(hours);
            const unsigned long long mi = static_cast<unsigned long long>(minutes);
            const unsigned long long s = static_cast<unsigned long long>(seconds);
            if (days > 0) {
                std::snprintf(up, sizeof(up), "%llud %02llu:%02llu:%02llu",
                              static_cast<unsigned long long>(days), h, mi, s);
            } else {
                std::snprintf(up, sizeof(up), "%02llu:%02llu:%02llu", h, mi, s);
            }
            out << "  uptime " << up;
            if (status.procs >= 0) {
                out.precision(2);
                out << "  load " << status.load[0] << ' ' << status.load[1]
                    << ' ' << status.load[2] << "  procs " << status.procs;
            }
            out << "\r\nEND\r\n";
            reply(client, out.str());
            return;
        }
        if (what == "control") {
            if (!config_->has_control()) {
                reply(client, "ERR 未配置 control\r\n");
                return;
            }
            const ControlConfig& ctl = config_->control();
            std::ostringstream out;
            out << "OK control model=" << (ctl.model.empty() ? "default-8" : ctl.model)
                << " port=" << ctl.port_label << "(" << ctl.port_name
                << ", " << ctl.port_settings << ")"
                << " slave=" << ctl.slave_id
                << " do_start=" << ctl.do_start_addr
                << " di_start=" << ctl.di_start_addr
                << "\r\n";
            for (const auto& ch : ctl.do_channels) {
                out << "  do" << static_cast<int>(ch.do_no)
                    << " " << ch.name
                    << " " << (ch.label.empty() ? "-" : ch.label)
                    << " power_on=" << ch.power_on
                    << " nc=" << (ch.nc ? 1 : 0)
                    << " confirm=";
                if (ch.confirm_di < 0) {
                    out << "none";
                } else {
                    out << "di" << ch.confirm_di << "/"
                        << (ch.confirm_value != 0 ? "on" : "off");
                }
                out << " timeout_ms=" << ch.confirm_timeout_ms
                    << "\r\n";
            }
            for (const auto& ch : ctl.di_channels) {
                out << "  di" << static_cast<int>(ch.di_no)
                    << " " << ch.name
                    << " " << (ch.label.empty() ? "-" : ch.label)
                    << "\r\n";
            }
            out << "END\r\n";
            reply(client, out.str());
            return;
        }
        if (what == "alarm") {
            const std::vector<AlarmRuleConfig>& rules = config_->alarm_rules();
            std::ostringstream out;
            out << "OK alarm count=" << rules.size() << "\r\n";
            for (const auto& rule : rules) {
                out << "  code=" << rule.code
                    << " name=" << rule.name
                    << " label=" << (rule.label.empty() ? "-" : rule.label)
                    << " tag=" << rule.tag;
                if (rule.condition.type == AlarmCondition::Type::Status) {
                    out << " status=" << rule.condition.value;
                } else if (rule.condition.has_max) {
                    out << " max=" << rule.condition.max_value;
                } else {
                    out << " min=" << rule.condition.min_value;
                }
                if (rule.has_linkage) {
                    out << " linkage=do" << rule.linkage.do_no
                        << ":" << (rule.linkage.target ? 1 : 0)
                        << " restore=" << (rule.linkage.restore ? 1 : 0);
                }
                out << " delay=" << rule.delay
                    << " enable=" << (rule.enable ? 1 : 0)
                    << "\r\n";
            }
            out << "END\r\n";
            reply(client, out.str());
            return;
        }
        if (what != "snap") {
            reply(client, "ERR usage: get snap | get control | get alarm | get sys | get config\r\n");
            return;
        }
        const std::vector<PointValue> values =
            values_ ? values_() : std::vector<PointValue>();
        const std::vector<TagDef>& tags = tags_->table.tags;

        struct Row {
            std::string id;
            std::string name;
            std::string value;
            std::string unit;
            std::string port;
            std::string channel;
            std::string ts;
            std::string label;
        };
        std::vector<Row> rows;
        rows.reserve(tags.size());
        std::size_t id_width = 0;
        std::size_t name_width = 0;
        std::size_t value_width = 0;
        std::size_t unit_width = 0;
        std::size_t port_width = 0;
        std::size_t channel_width = 0;
        std::size_t ts_width = 0;
        for (std::size_t i = 0; i < tags.size(); ++i) {
            const TagDef& tag = tags[i];
            Row row;
            row.id = std::to_string(tag.id);
            row.name = tag_name(tag);
            row.unit = tag.reg->unit.empty() ? "-" : tag.reg->unit;
            row.port = port_text(*config_, tag);
            row.channel = channel_text(*config_, tag);
            row.label = tag_label(tag);
            if (row.label.empty()) row.label = "-";
            if (i < values.size()) {
                const PointValue& value = values[i];
                std::ostringstream text;
                text << value.value;
                row.value = text.str();
                text.str("");
                text.clear();
                text << value.ts_ms;
                row.ts = text.str();
            } else {
                row.value = "<nodata>";
                row.ts = "-";
            }
            widen(id_width, row.id);
            widen(name_width, row.name);
            widen(value_width, row.value);
            widen(unit_width, row.unit);
            widen(port_width, row.port);
            widen(channel_width, row.channel);
            widen(ts_width, row.ts);
            rows.push_back(std::move(row));
        }

        for (const auto& def : tags_->computed) {
            if (def.id >= values.size()) break;
            const FormulaConfig& formula = *def.formula;
            const PointValue& value = values[def.id];
            Row row;
            row.id = std::to_string(def.id);
            row.name = formula.name;
            row.unit = formula.unit.empty() ? "-" : formula.unit;
            row.port = "-";
            row.channel = "computed";
            row.label = display_name(formula);
            std::ostringstream text;
            text << value.value;
            row.value = text.str();
            text.str("");
            text.clear();
            text << value.ts_ms;
            row.ts = text.str();
            widen(id_width, row.id);
            widen(name_width, row.name);
            widen(value_width, row.value);
            widen(unit_width, row.unit);
            widen(port_width, row.port);
            widen(channel_width, row.channel);
            widen(ts_width, row.ts);
            rows.push_back(std::move(row));
        }

        // 列对齐输出：tagid/value/ts 右对齐，其余左对齐；中文 label 固定最后一列。
        std::ostringstream out;
        out << "OK snap count=" << rows.size() << "\r\n";
        for (const Row& row : rows) {
            out << "  " << pad_left(row.id, id_width)
                << " " << pad_right(row.name, name_width)
                << " " << pad_left(row.value, value_width)
                << " " << pad_right(row.unit, unit_width)
                << " " << pad_right(row.port, port_width)
                << " " << pad_right(row.channel, channel_width)
                << " " << pad_left(row.ts, ts_width)
                << " " << row.label
                << "\r\n";
        }
        out << "END\r\n";
        reply(client, out.str());
        return;
    }

    if (command == "ctl") {
        std::string do_token;
        std::string value_token;
        in >> do_token >> value_token;
        if (do_token == "release") {
            int rel_no = -1;
            if (value_token.compare(0, 3, "do=") == 0) {
                rel_no = parse_int(value_token.substr(3));
            }
            if (rel_no < 0 || rel_no >= kDoCount || !override_clear_) {
                reply(client, "ERR usage: ctl release do=<0..7>\r\n");
                return;
            }
            override_clear_(static_cast<uint8_t>(rel_no));
            reply(client, "OK release do=" + std::to_string(rel_no) + "\r\n");
            return;
        }
        int do_no = -1;
        if (do_token.compare(0, 3, "do=") == 0) {
            do_no = parse_int(do_token.substr(3));
        }
        const int target = parse_int(value_token);
        if (do_no < 0 || do_no >= kDoCount || (target != 0 && target != 1)) {
            reply(client, "ERR usage: ctl do=<0..7> <0|1>\r\n");
            return;
        }
        if (!executor_) {
            reply(client, "ERR ctl 不可用（控制回路未启动）\r\n");
            return;
        }
        const uint64_t cmd_id = next_cmd_id_++;
        reply(client, "OK accepted cmd=" + std::to_string(cmd_id) + "\r\n");

        ControlRequest request;
        request.cmd_id = cmd_id;
        request.do_no = static_cast<uint8_t>(do_no);
        request.target = (target != 0);
        request.manual = true;
        const ControlResult result = executor_(request);

        std::ostringstream out;
        out << (result.ok ? "OK" : "ERR") << " done cmd=" << cmd_id
            << " do=" << do_no << " value=" << target
            << " ok=" << (result.ok ? 1 : 0);
        if (result.actual_di >= 0) out << " di=" << result.actual_di;
        if (!result.ok) out << " err=" << static_cast<int>(result.err_code);
        out << "\r\n";
        reply(client, out.str());
        return;
    }

    reply(client, "ERR unknown command: " + command + "（help 查看命令）\r\n");
}

void ConsoleServer::handle_put_config(const std::string& line, std::intptr_t client,
                                      std::string& buffer) {
    const std::size_t kMaxConfigBytes = 1024 * 1024;

    const std::string arg = line.size() > 11 ? line.substr(11) : std::string();
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(arg.c_str(), &end, 10);
    if (arg.empty() || end == nullptr || *end != '\0' || parsed == 0 ||
        parsed > kMaxConfigBytes) {
        reply(client, "ERR usage: put config <1..1048576>\r\n");
        return;
    }
    if (config_path_.empty()) {
        reply(client, "ERR 未配置配置文件路径\r\n");
        return;
    }
    const std::size_t need = static_cast<std::size_t>(parsed);

    std::string payload;
    if (buffer.size() >= need) {
        payload.assign(buffer, 0, need);
        buffer.erase(0, need);
    } else {
        payload.swap(buffer);
        buffer.clear();
        const socket_t fd = static_cast<socket_t>(client);
        char chunk[512];
        int idle = 0;
        while (payload.size() < need && !stop_) {
            const int received = recv(fd, chunk, sizeof(chunk), 0);
            if (received == 0) {
                reply(client, "ERR 上传中断：连接已关闭\r\n");
                return;
            }
            if (received < 0) {
                if (recv_would_block()) {
                    if (++idle > 10) {
                        reply(client, "ERR 上传超时\r\n");
                        return;
                    }
                    continue;
                }
                reply(client, "ERR 上传读取失败\r\n");
                return;
            }
            idle = 0;
            const std::size_t remaining = need - payload.size();
            const std::size_t take = static_cast<std::size_t>(received) < remaining
                                         ? static_cast<std::size_t>(received)
                                         : remaining;
            payload.append(chunk, take);
            if (static_cast<std::size_t>(received) > take) {
                buffer.append(chunk + take, static_cast<std::size_t>(received) - take);
            }
        }
        if (stop_) return;
    }

    // 先落临时文件并完整校验（解析 + 点表编译），不通过则原配置保持不变
    const std::string tmp_path = config_path_ + ".new";
    {
        std::ofstream out(tmp_path.c_str(), std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            reply(client, "ERR 无法写入临时配置文件\r\n");
            return;
        }
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        out.close();
        if (!out) {
            std::remove(tmp_path.c_str());
            reply(client, "ERR 写入临时配置文件失败\r\n");
            return;
        }
    }

    ModbusConfig uploaded;
    std::string error;
    if (!uploaded.load_config(tmp_path, error)) {
        std::remove(tmp_path.c_str());
        reply(client, "ERR " + error + "\r\n");
        return;
    }
    CompiledTags uploaded_tags;
    if (!compile_tags(uploaded, uploaded_tags, error)) {
        std::remove(tmp_path.c_str());
        reply(client, "ERR " + error + "\r\n");
        return;
    }

    // 备份旧配置（尽力而为），再替换
    {
        std::ifstream old_file(config_path_.c_str(), std::ios::binary);
        if (old_file.is_open()) {
            std::ofstream bak((config_path_ + ".bak").c_str(),
                              std::ios::binary | std::ios::trunc);
            if (bak.is_open()) bak << old_file.rdbuf();
        }
    }
    std::remove(config_path_.c_str());
    if (std::rename(tmp_path.c_str(), config_path_.c_str()) != 0) {
        std::remove(tmp_path.c_str());
        reply(client, "ERR 替换配置文件失败（旧文件已备份为 .bak）\r\n");
        return;
    }
    reply(client, "OK saved " + std::to_string(need) + " bytes (restart to apply)\r\n");
}

void ConsoleServer::reply(std::intptr_t client, const std::string& text) {
    const socket_t fd = static_cast<socket_t>(client);
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    std::size_t sent = 0;
    while (sent < text.size()) {
        const int n = send(fd, text.data() + sent,
                           static_cast<int>(text.size() - sent), flags);
        if (n <= 0) return;
        sent += static_cast<std::size_t>(n);
    }
}
