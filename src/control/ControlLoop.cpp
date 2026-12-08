#include "control/ControlLoop.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>

namespace {

const int64_t kReconnectIntervalMs = 5000;   // 控制口重连尝试最小间隔
const int kReadbackTries = 3;                // 写后回读次数（继电器状态刷新有毫秒级滞后）
const int kReadbackIntervalMs = 20;          // 回读重试间隔

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

bool split_host_port(const std::string& text, std::string& host, int& port) {
    const std::size_t pos = text.rfind(':');
    if (pos == std::string::npos || pos == 0 || pos + 1 >= text.size()) return false;
    const std::string port_text = text.substr(pos + 1);
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(port_text.c_str(), &end, 10);
    if (end == port_text.c_str() || *end != '\0' || errno == ERANGE) return false;
    if (value <= 0 || value > 65535) return false;
    host = text.substr(0, pos);
    port = static_cast<int>(value);
    return true;
}

} // namespace

ControlLoop::ControlLoop() : running_(false) {
    for (auto& v : di_cache_) v = ControlIoValue();
    for (auto& v : do_cache_) v = ControlIoValue();
    for (auto& v : override_until_) v.store(0);
}

ControlLoop::~ControlLoop() {
    stop();
}

bool ControlLoop::start(const ControlConfig& config, std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> bus_lock(bus_mutex_);
    if (running_) {
        error = "控制回路已在运行";
        return false;
    }

    if (config.slave_id < 0) {
        error = "控制回路未配置从站地址";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        config_ = config;
        for (auto& v : di_cache_) v = ControlIoValue();
        for (auto& v : do_cache_) v = ControlIoValue();
    }
    if (!open_client(error)) return false;

    for (auto& v : override_until_) v.store(0);
    link_down_ = false;
    last_reconnect_ms_ = 0;
    running_ = true;
    apply_power_on();
    return true;
}

void ControlLoop::set_state_path(const std::string& path) {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    state_path_ = path;
}

void ControlLoop::stop() {
    std::lock_guard<std::mutex> bus_lock(bus_mutex_);
    running_ = false;
    client_.close();
}

bool ControlLoop::open_client(std::string& error) {
    if (config_.port_settings == "tcp") {
        std::string host;
        int port = 0;
        if (!split_host_port(config_.port_name, host, port)) {
            error = "控制口地址非法: " + config_.port_name;
            return false;
        }
        if (!client_.open_tcp(host, port, config_.slave_id)) {
            error = client_.get_error();
            return false;
        }
        return true;
    }

    SerialSettings settings;
    if (!ModbusClient::parse_serial_settings(config_.port_settings, settings)) {
        error = settings.error;
        return false;
    }
    if (!client_.open_rtu(config_.port_name, settings, config_.slave_id)) {
        error = client_.get_error();
        return false;
    }
    return true;
}

ControlResult ControlLoop::execute(const ControlRequest& request) {
    std::lock_guard<std::mutex> bus_lock(bus_mutex_);

    ControlResult result;
    result.cmd_id = request.cmd_id;

    if (!running_) {
        result.err_code = ControlError::NotRunning;
        return result;
    }

    const DOChannelConfig* channel = find_do(request.do_no);
    if (channel == nullptr) {
        result.err_code = ControlError::NoChannel;
        return result;
    }

    const bool physical = request.target != channel->nc;
    if (!write_do(channel->do_no, physical)) {
        result.err_code = ControlError::DoWriteFailed;
        return result;
    }

    // 写成功即视为人工意图已下发：开窗 + 落盘；回读/DI 校验只决定 result.ok
    const int64_t ts = now_ms();
    if (request.manual && config_.manual_override_ms > 0) {
        override_until_[channel->do_no].store(ts + config_.manual_override_ms);
    }

    {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        ControlIoValue& do_val = do_cache_[channel->do_no];
        do_val.value = physical;
        do_val.quality = Quality::Good;
        do_val.ts_ms = ts;
    }
    save_state();

    // 写后回读：继电器状态刷新有毫秒级滞后，短重试后再判失败
    bool readback = false;
    bool matched = false;
    bool read_ok = false;
    for (int attempt = 0; attempt < kReadbackTries; ++attempt) {
        if (attempt > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kReadbackIntervalMs));
        }
        if (!read_do_bit(channel->do_no, readback)) continue;
        read_ok = true;
        matched = readback == physical;
        if (matched) break;
    }
    if (!matched) {
        if (read_ok) {
            // 读成功但值与写入不符：该路质量置 Timeout，待 poll_do 校正
            std::lock_guard<std::mutex> lock(cache_mutex_);
            do_cache_[channel->do_no].quality = Quality::Timeout;
        }
        result.err_code = ControlError::DoReadbackFailed;
        return result;
    }

    if (channel->confirm_di < 0) {
        result.ok = true;
        result.err_code = ControlError::None;
        return result;
    }

    const int interval = config_.confirm_poll_interval_ms > 0
                             ? config_.confirm_poll_interval_ms
                             : 50;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(channel->confirm_timeout_ms);

    // 期望按逻辑态计算：confirm.status = 设备逻辑开时的 DI 期望值
    const int expected = request.target ? channel->confirm_value
                                        : !channel->confirm_value;
    bool confirmed = false;
    bool di_read_failed = false;
    for (;;) {
        bool ok = false;
        const int bit = read_di_bit(channel->confirm_di, ok);
        if (ok) {
            result.actual_di = bit;
            if (bit == expected) {
                confirmed = true;
                break;
            }
        } else {
            di_read_failed = true;
        }

        if (std::chrono::steady_clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(interval));
    }

    result.ok = confirmed;
    if (!confirmed) {
        result.err_code = di_read_failed ? ControlError::DiReadFailed
                                         : ControlError::ConfirmTimeout;
    }
    return result;
}

void ControlLoop::poll_di() {
    std::lock_guard<std::mutex> bus_lock(bus_mutex_);
    if (!running_) return;

    uint8_t bits[kIoCount] = {0};
    const int64_t ts = now_ms();
    if (!read_di_block(bits)) return;     // 失败时 read_di_block 已置 Timeout 并安排重连
    const int count = io_count();
    std::lock_guard<std::mutex> cache_lock(cache_mutex_);
    for (int i = 0; i < count; ++i) {
        di_cache_[i].value = bits[i] != 0;
        di_cache_[i].quality = Quality::Good;
        di_cache_[i].ts_ms = ts;
    }
}

void ControlLoop::poll_do() {
    std::lock_guard<std::mutex> bus_lock(bus_mutex_);
    if (!running_) return;

    uint8_t bits[kIoCount] = {0};
    const int64_t ts = now_ms();
    if (!read_do_block(bits)) return;     // 失败时 read_do_block 已置 Timeout 并安排重连
    const int count = io_count();
    std::lock_guard<std::mutex> cache_lock(cache_mutex_);
    for (int i = 0; i < count; ++i) {
        do_cache_[i].value = bits[i] != 0;
        do_cache_[i].quality = Quality::Good;
        do_cache_[i].ts_ms = ts;
    }
}

ControlIoValue ControlLoop::di(uint8_t di_no) const {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    if (di_no >= kIoCount) return ControlIoValue();
    return di_cache_[di_no];
}

ControlIoValue ControlLoop::do_state(uint8_t do_no) const {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    if (do_no >= kIoCount) return ControlIoValue();
    return do_cache_[do_no];
}

uint16_t ControlLoop::di_mask() const {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    uint16_t mask = 0;
    for (int i = 0; i < kIoCount; ++i) {
        if (di_cache_[i].value) mask |= static_cast<uint16_t>(1u << i);
    }
    return mask;
}

uint16_t ControlLoop::do_mask() const {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    uint16_t mask = 0;
    for (int i = 0; i < kIoCount; ++i) {
        const bool logical = do_cache_[i].value != channel_nc(static_cast<uint8_t>(i));
        if (logical) mask |= static_cast<uint16_t>(1u << i);
    }
    return mask;
}

ControlIoValue ControlLoop::logical_do(uint8_t do_no) const {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    if (do_no >= kIoCount) return ControlIoValue();
    ControlIoValue value = do_cache_[do_no];
    value.value = value.value != channel_nc(do_no);
    return value;
}

int64_t ControlLoop::manual_override_until(uint8_t do_no) const {
    if (do_no >= kIoCount) return 0;
    const int64_t until = override_until_[do_no].load();
    return until > now_ms() ? until : 0;
}

void ControlLoop::clear_manual_override(uint8_t do_no) {
    if (do_no >= kIoCount) return;
    override_until_[do_no].store(0);
}

const DOChannelConfig* ControlLoop::find_do(uint8_t do_no) const {
    for (const auto& ch : config_.do_channels) {
        if (ch.do_no == do_no) return &ch;
    }
    return nullptr;
}

bool ControlLoop::channel_nc(uint8_t do_no) const {
    const DOChannelConfig* ch = find_do(do_no);
    return ch != nullptr && ch->nc;
}

void ControlLoop::apply_power_on() {
    std::array<bool, kIoCount> saved{};
    const bool have_saved = load_state(saved);
    bool dirty = false;
    for (const auto& ch : config_.do_channels) {
        if (ch.do_no >= kIoCount) continue;
        bool target = false;                    // 逻辑态
        if (ch.power_on == "on") {
            target = true;
        } else if (ch.power_on == "last") {
            target = have_saved && saved[ch.do_no];
        }
        const bool physical = target != ch.nc;
        if (!write_do(ch.do_no, physical)) continue;
        {
            std::lock_guard<std::mutex> lock(cache_mutex_);
            ControlIoValue& value = do_cache_[ch.do_no];
            value.value = physical;
            value.quality = Quality::Good;
            value.ts_ms = now_ms();
        }
        dirty = true;
    }
    if (dirty) save_state();
}

void ControlLoop::save_state() const {
    std::string path;
    std::array<bool, kIoCount> values{};
    {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        path = state_path_;
        if (path.empty()) return;
        for (int i = 0; i < kIoCount; ++i) {
            values[i] = do_cache_[i].value != channel_nc(static_cast<uint8_t>(i));
        }
    }

    std::ofstream out(path.c_str(), std::ios::trunc);
    if (!out) return;
    out << "v2\n";                          // v2 = 逻辑态；无标记旧文件为物理态
    for (int i = 0; i < kIoCount; ++i) {
        out << i << '=' << (values[i] ? 1 : 0) << '\n';
    }
}

bool ControlLoop::load_state(std::array<bool, kIoCount>& values) const {
    std::string path;
    {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        path = state_path_;
    }
    if (path.empty()) return false;
    std::ifstream in(path.c_str());
    if (!in) return false;
    bool any = false;
    bool logical_format = false;
    bool first_line = true;
    std::string line;
    while (std::getline(in, line)) {
        if (first_line) {
            first_line = false;
            if (line == "v2") {
                logical_format = true;
                continue;
            }
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const int no = std::atoi(line.substr(0, eq).c_str());
        if (no < 0 || no >= kIoCount) continue;
        const bool stored = std::atoi(line.c_str() + eq + 1) != 0;
        values[no] = logical_format ? stored
                                    : stored != channel_nc(static_cast<uint8_t>(no));
        any = true;
    }
    return any;
}

bool ControlLoop::read_di_block(uint8_t* bits) {
    // 按型号路数读取（4/8）；不存在的通道由缓存 quality 保持 Bad
    if (!client_.set_slave_id(config_.slave_id) ||
        !client_.read_discrete_inputs(config_.di_start_addr, io_count(), bits)) {
        note_bus_failure();
        return false;
    }
    note_bus_success();
    return true;
}

bool ControlLoop::read_do_block(uint8_t* bits) {
    // 按型号路数读取（4/8）；不存在的通道由缓存 quality 保持 Bad
    if (!client_.set_slave_id(config_.slave_id) ||
        !client_.read_coils(config_.do_start_addr, io_count(), bits)) {
        note_bus_failure();
        return false;
    }
    note_bus_success();
    return true;
}

int ControlLoop::io_count() const {
    return config_.model == "ZQWL-IO-CN1R4" ? 4 : kIoCount;
}

bool ControlLoop::write_do(uint8_t do_no, bool value) {
    if (config_.model == "ZQWL-IO-CN1R4" && do_no > 3) {
        std::cerr << "[control] ZQWL-IO-CN1R4 只有 DO0~3，do_no="
                  << static_cast<int>(do_no) << " 操作失败\n";
        return false;
    }
    if (!client_.set_slave_id(config_.slave_id) ||
        !client_.write_coil(config_.do_start_addr + do_no, value)) {
        note_bus_failure();
        return false;
    }
    note_bus_success();
    return true;
}

void ControlLoop::mark_di_timeout() {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    for (auto& v : di_cache_) {
        if (v.quality != Quality::Bad) v.quality = Quality::Timeout;
    }
}

void ControlLoop::mark_do_timeout() {
    std::lock_guard<std::mutex> lock(cache_mutex_);
    for (auto& v : do_cache_) {
        if (v.quality != Quality::Bad) v.quality = Quality::Timeout;
    }
}

int ControlLoop::read_di_bit(int di_no, bool& ok) {
    if (di_no >= io_count()) {
        ok = false;
        return -1;
    }
    uint8_t bits[kIoCount] = {0};
    const int64_t ts = now_ms();
    if (!read_di_block(bits)) {
        ok = false;
        return -1;
    }
    {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        const int count = io_count();
        for (int i = 0; i < count; ++i) {
            di_cache_[i].value = bits[i] != 0;
            di_cache_[i].quality = Quality::Good;
            di_cache_[i].ts_ms = ts;
        }
    }
    ok = true;
    return bits[di_no] != 0 ? 1 : 0;
}

bool ControlLoop::read_do_bit(uint8_t do_no, bool& value) {
    uint8_t bits[1] = {0};
    if (!client_.set_slave_id(config_.slave_id) ||
        !client_.read_coils(config_.do_start_addr + do_no, 1, bits)) {
        note_bus_failure();
        return false;
    }
    note_bus_success();
    value = bits[0] != 0;
    return true;
}

void ControlLoop::note_bus_failure() {
    mark_di_timeout();
    mark_do_timeout();
    if (!link_down_) {
        link_down_ = true;
        std::cerr << "[control] 通讯失败，DI/DO 置 Timeout："
                  << client_.get_error() << "\n";
    }

    const int64_t now = now_ms();
    if (now - last_reconnect_ms_ < kReconnectIntervalMs) return;
    last_reconnect_ms_ = now;

    // 重连 = 关闭后按原配置重新打开；成功即恢复，失败等下一个 5s 窗口再试
    client_.close();
    std::string error;
    if (open_client(error)) {
        link_down_ = false;
        last_reconnect_ms_ = 0;
        std::cout << "[control] 通讯恢复\n";
    }
}

void ControlLoop::note_bus_success() {
    if (!link_down_) return;
    link_down_ = false;
    std::cout << "[control] 通讯恢复\n";
}
