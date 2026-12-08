#include "control/ControlLoop.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>

namespace {

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

bool split_host_port(const std::string& text, std::string& host, int& port) {
    const std::size_t pos = text.rfind(':');
    if (pos == std::string::npos || pos == 0 || pos + 1 >= text.size()) return false;
    host = text.substr(0, pos);
    port = std::atoi(text.c_str() + pos + 1);
    return port > 0 && port <= 65535;
}

} // namespace

ControlLoop::ControlLoop() : running_(false) {
    for (auto& v : di_cache_) v = ControlIoValue();
    for (auto& v : do_cache_) v = ControlIoValue();
}

ControlLoop::~ControlLoop() {
    stop();
}

bool ControlLoop::start(const ControlConfig& config, std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_) {
        error = "控制回路已在运行";
        return false;
    }

    config_ = config;
    if (config_.slave_id < 0) {
        error = "控制回路未配置从站地址";
        return false;
    }
    if (!open_client(error)) return false;

    for (auto& v : di_cache_) v = ControlIoValue();
    for (auto& v : do_cache_) v = ControlIoValue();
    running_ = true;
    apply_power_on();
    return true;
}

void ControlLoop::set_state_path(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    state_path_ = path;
}

void ControlLoop::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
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
    std::lock_guard<std::mutex> lock(mutex_);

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

    if (!write_do(channel->do_no, request.target)) {
        result.err_code = ControlError::DoWriteFailed;
        return result;
    }

    ControlIoValue& do_val = do_cache_[channel->do_no];
    do_val.value = request.target;
    do_val.quality = Quality::Good;
    do_val.ts_ms = now_ms();
    save_state();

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
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) return;

    uint8_t bits[kIoCount] = {0};
    const int64_t ts = now_ms();
    if (!read_di_block(bits)) {
        mark_di_timeout();
        return;
    }
    for (int i = 0; i < kIoCount; ++i) {
        di_cache_[i].value = bits[i] != 0;
        di_cache_[i].quality = Quality::Good;
        di_cache_[i].ts_ms = ts;
    }
}

void ControlLoop::poll_do() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) return;

    uint8_t bits[kIoCount] = {0};
    const int64_t ts = now_ms();
    if (!read_do_block(bits)) {
        mark_do_timeout();
        return;
    }
    for (int i = 0; i < kIoCount; ++i) {
        do_cache_[i].value = bits[i] != 0;
        do_cache_[i].quality = Quality::Good;
        do_cache_[i].ts_ms = ts;
    }
}

ControlIoValue ControlLoop::di(uint8_t di_no) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (di_no >= kIoCount) return ControlIoValue();
    return di_cache_[di_no];
}

ControlIoValue ControlLoop::do_state(uint8_t do_no) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (do_no >= kIoCount) return ControlIoValue();
    return do_cache_[do_no];
}

uint16_t ControlLoop::di_mask() const {
    std::lock_guard<std::mutex> lock(mutex_);
    uint16_t mask = 0;
    for (int i = 0; i < kIoCount; ++i) {
        if (di_cache_[i].value) mask |= static_cast<uint16_t>(1u << i);
    }
    return mask;
}

uint16_t ControlLoop::do_mask() const {
    std::lock_guard<std::mutex> lock(mutex_);
    uint16_t mask = 0;
    for (int i = 0; i < kIoCount; ++i) {
        if (do_cache_[i].value) mask |= static_cast<uint16_t>(1u << i);
    }
    return mask;
}

const DOChannelConfig* ControlLoop::find_do(uint8_t do_no) const {
    for (const auto& ch : config_.do_channels) {
        if (ch.do_no == do_no) return &ch;
    }
    return nullptr;
}

void ControlLoop::apply_power_on() {
    std::array<bool, kIoCount> saved{};
    const bool have_saved = load_state(saved);
    bool dirty = false;
    for (const auto& ch : config_.do_channels) {
        if (ch.do_no >= kIoCount) continue;
        bool target = false;
        if (ch.power_on == "on") {
            target = true;
        } else if (ch.power_on == "last") {
            target = have_saved && saved[ch.do_no];
        }
        if (!write_do(ch.do_no, target)) continue;
        ControlIoValue& value = do_cache_[ch.do_no];
        value.value = target;
        value.quality = Quality::Good;
        value.ts_ms = now_ms();
        dirty = true;
    }
    if (dirty) save_state();
}

void ControlLoop::save_state() const {
    if (state_path_.empty()) return;
    std::ofstream out(state_path_.c_str(), std::ios::trunc);
    if (!out) return;
    for (int i = 0; i < kIoCount; ++i) {
        out << i << '=' << (do_cache_[i].value ? 1 : 0) << '\n';
    }
}

bool ControlLoop::load_state(std::array<bool, kIoCount>& values) const {
    if (state_path_.empty()) return false;
    std::ifstream in(state_path_.c_str());
    if (!in) return false;
    bool any = false;
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const int no = std::atoi(line.substr(0, eq).c_str());
        if (no < 0 || no >= kIoCount) continue;
        values[no] = std::atoi(line.c_str() + eq + 1) != 0;
        any = true;
    }
    return any;
}

bool ControlLoop::read_di_block(uint8_t* bits) {
    if (!client_.set_slave_id(config_.slave_id)) return false;
    if (config_.model == "ZQWL-IO-CN1R4") {
        // 4 路模块单帧最多读 4 点，bits[4..7] 保持 0
        return client_.read_discrete_inputs(config_.di_start_addr, 4, bits);
    }
    // default：8 路设备；设备侧路数由型号分支决定，与逻辑 kIoCount 无关
    return client_.read_discrete_inputs(config_.di_start_addr, 8, bits);
}

bool ControlLoop::read_do_block(uint8_t* bits) {
    if (!client_.set_slave_id(config_.slave_id)) return false;
    if (config_.model == "ZQWL-IO-CN1R4") {
        // 4 路模块单帧最多读 4 点，bits[4..7] 保持 0
        return client_.read_coils(config_.do_start_addr, 4, bits);
    }
    // default：8 路设备；设备侧路数由型号分支决定，与逻辑 kIoCount 无关
    return client_.read_coils(config_.do_start_addr, 8, bits);
}

bool ControlLoop::write_do(uint8_t do_no, bool value) {
    if (!client_.set_slave_id(config_.slave_id)) return false;
    if (config_.model == "ZQWL-IO-CN1R4") {
        if (do_no > 3) {
            std::cerr << "[control] ZQWL-IO-CN1R4 只有 DO0~3，do_no="
                      << static_cast<int>(do_no) << " 操作失败\n";
            return false;
        }
        return client_.write_coil(config_.do_start_addr + do_no, value);
    }
    return client_.write_coil(config_.do_start_addr + do_no, value);
}

void ControlLoop::mark_di_timeout() {
    for (auto& v : di_cache_) {
        if (v.quality != Quality::Bad) v.quality = Quality::Timeout;
    }
}

void ControlLoop::mark_do_timeout() {
    for (auto& v : do_cache_) {
        if (v.quality != Quality::Bad) v.quality = Quality::Timeout;
    }
}

int ControlLoop::read_di_bit(int di_no, bool& ok) {
    uint8_t bits[kIoCount] = {0};
    const int64_t ts = now_ms();
    if (!read_di_block(bits)) {
        ok = false;
        mark_di_timeout();
        return -1;
    }
    for (int i = 0; i < kIoCount; ++i) {
        di_cache_[i].value = bits[i] != 0;
        di_cache_[i].quality = Quality::Good;
        di_cache_[i].ts_ms = ts;
    }
    ok = true;
    return bits[di_no] != 0 ? 1 : 0;
}
