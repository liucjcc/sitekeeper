#include "bus/ModbusClient.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

#include <modbus.h>

namespace {

std::string lower_trim(const std::string& token) {
    std::string out;
    for (char c : token) {
        if (c == ' ' || c == '\t') continue;
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool is_all_digits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

} // namespace

ModbusClient::ModbusClient() = default;

ModbusClient::~ModbusClient() {
    close();
}

bool ModbusClient::parse_serial_settings(const std::string& config, SerialSettings& settings) {
    settings = SerialSettings();

    std::stringstream ss(config);
    std::string token;
    while (std::getline(ss, token, ',')) {
        const std::string t = lower_trim(token);
        if (t.empty()) continue;

        if (is_all_digits(t)) {
            const int v = std::atoi(t.c_str());
            const int bauds[] = {300, 600, 1200, 2400, 4800, 9600,
                                 14400, 19200, 38400, 57600, 115200,
                                 230400, 460800};
            bool is_baud = false;
            for (int b : bauds) {
                if (v == b) { is_baud = true; break; }
            }
            if (is_baud) {
                settings.baudrate = v;
            } else if (v >= 5 && v <= 8) {
                settings.databits = v;
            } else if (v == 1 || v == 2) {
                settings.stopbits = v;
            } else {
                settings.valid = false;
                settings.error = "未知串口参数: " + t;
                return false;
            }
            continue;
        }

        if (t == "n" || t == "none") {
            settings.parity = 'N';
        } else if (t == "o" || t == "odd") {
            settings.parity = 'O';
        } else if (t == "e" || t == "even") {
            settings.parity = 'E';
        } else {
            settings.valid = false;
            settings.error = "未知串口参数: " + t;
            return false;
        }
    }
    return true;
}

bool ModbusClient::open_rtu(const std::string& device, const SerialSettings& settings,
                            int slave_id) {
    close();

    modbus_t* ctx = modbus_new_rtu(device.c_str(), settings.baudrate,
                                   settings.parity, settings.databits, settings.stopbits);
    if (ctx == nullptr) {
        error_ = "modbus_new_rtu 失败";
        return false;
    }
    if (modbus_set_slave(ctx, slave_id) != 0) {
        errno_ = errno;
        error_ = std::string("设置从站地址失败: ") + modbus_strerror(errno_);
        modbus_free(ctx);
        return false;
    }
    if (modbus_connect(ctx) == -1) {
        errno_ = errno;
        error_ = std::string("打开串口失败: ") + modbus_strerror(errno_);
        modbus_free(ctx);
        return false;
    }
    ctx_ = ctx;
    return true;
}

bool ModbusClient::open_tcp(const std::string& host, int port, int slave_id) {
    close();

    modbus_t* ctx = modbus_new_tcp(host.c_str(), port);
    if (ctx == nullptr) {
        error_ = "modbus_new_tcp 失败";
        return false;
    }
    if (modbus_set_slave(ctx, slave_id) != 0) {
        errno_ = errno;
        error_ = std::string("设置从站地址失败: ") + modbus_strerror(errno_);
        modbus_free(ctx);
        return false;
    }
    if (modbus_connect(ctx) == -1) {
        errno_ = errno;
        error_ = std::string("TCP 连接失败: ") + modbus_strerror(errno_);
        modbus_free(ctx);
        return false;
    }
    ctx_ = ctx;
    return true;
}

void ModbusClient::close() {
    if (ctx_ == nullptr) return;
    modbus_t* ctx = static_cast<modbus_t*>(ctx_);
    modbus_close(ctx);
    modbus_free(ctx);
    ctx_ = nullptr;
}

bool ModbusClient::set_slave_id(int slave_id) {
    if (ctx_ == nullptr) {
        error_ = "设备未打开";
        return false;
    }
    if (modbus_set_slave(static_cast<modbus_t*>(ctx_), slave_id) != 0) {
        errno_ = errno;
        error_ = std::string("设置从站地址失败: ") + modbus_strerror(errno_);
        return false;
    }
    return true;
}

bool ModbusClient::set_response_timeout(int timeout_ms) {
    if (ctx_ == nullptr) {
        error_ = "设备未打开";
        return false;
    }
    const uint32_t sec = static_cast<uint32_t>(timeout_ms / 1000);
    const uint32_t usec = static_cast<uint32_t>((timeout_ms % 1000) * 1000);
    if (modbus_set_response_timeout(static_cast<modbus_t*>(ctx_), sec, usec) != 0) {
        errno_ = errno;
        error_ = std::string("设置响应超时失败: ") + modbus_strerror(errno_);
        return false;
    }
    return true;
}

bool ModbusClient::read_holding_registers(int start_addr, int count, uint16_t* buf) {
    if (ctx_ == nullptr) {
        error_ = "设备未打开";
        return false;
    }
    const int rc = modbus_read_registers(static_cast<modbus_t*>(ctx_), start_addr, count, buf);
    if (rc != count) {
        errno_ = errno;
        error_ = std::string("读保持寄存器失败: ") + modbus_strerror(errno_);
        return false;
    }
    return true;
}

bool ModbusClient::read_coils(int start_addr, int count, uint8_t* bits) {
    if (ctx_ == nullptr) {
        error_ = "设备未打开";
        return false;
    }
    const int rc = modbus_read_bits(static_cast<modbus_t*>(ctx_), start_addr, count, bits);
    if (rc != count) {
        errno_ = errno;
        error_ = std::string("读线圈失败: ") + modbus_strerror(errno_);
        return false;
    }
    return true;
}

bool ModbusClient::read_discrete_inputs(int start_addr, int count, uint8_t* bits) {
    if (ctx_ == nullptr) {
        error_ = "设备未打开";
        return false;
    }
    const int rc = modbus_read_input_bits(static_cast<modbus_t*>(ctx_), start_addr, count, bits);
    if (rc != count) {
        errno_ = errno;
        error_ = std::string("读离散输入失败: ") + modbus_strerror(errno_);
        return false;
    }
    return true;
}

bool ModbusClient::write_coil(int addr, bool value) {
    if (ctx_ == nullptr) {
        error_ = "设备未打开";
        return false;
    }
    if (modbus_write_bit(static_cast<modbus_t*>(ctx_), addr, value ? 1 : 0) != 1) {
        errno_ = errno;
        error_ = std::string("写线圈失败: ") + modbus_strerror(errno_);
        return false;
    }
    return true;
}

bool ModbusClient::write_coils(int start_addr, int count, const uint8_t* bits) {
    if (ctx_ == nullptr) {
        error_ = "设备未打开";
        return false;
    }
    const int rc = modbus_write_bits(static_cast<modbus_t*>(ctx_), start_addr, count, bits);
    if (rc != count) {
        errno_ = errno;
        error_ = std::string("写多个线圈失败: ") + modbus_strerror(errno_);
        return false;
    }
    return true;
}
