#pragma once

#include <string>

struct SerialSettings {
    int  baudrate = 9600;
    int  databits = 8;
    char parity = 'N';    // 'N' / 'O' / 'E'
    int  stopbits = 1;
    bool valid = true;
    std::string error;
};

// 串口 RTU / TCP 的 Modbus 客户端（基于 libmodbus）。
// 只做帧层事务，不含任何采集或控制策略。
class ModbusClient {
public:
    ModbusClient();
    ~ModbusClient();

    ModbusClient(const ModbusClient&) = delete;
    ModbusClient& operator=(const ModbusClient&) = delete;

    static bool parse_serial_settings(const std::string& config, SerialSettings& settings);

    bool open_rtu(const std::string& device, const SerialSettings& settings, int slave_id);
    bool open_tcp(const std::string& host, int port, int slave_id);
    void close();
    bool is_open() const { return ctx_ != nullptr; }

    bool set_slave_id(int slave_id);
    bool read_holding_registers(int start_addr, int count, uint16_t* buf);

    // 控制用功能码
    bool read_coils(int start_addr, int count, uint8_t* bits);            // 01
    bool read_discrete_inputs(int start_addr, int count, uint8_t* bits);  // 02
    bool write_coil(int addr, bool value);                                // 05
    bool write_coils(int start_addr, int count, const uint8_t* bits);     // 0F

    const std::string& get_error() const { return error_; }
    int get_errno() const { return errno_; }

private:
    void* ctx_ = nullptr;
    std::string error_;
    int errno_ = 0;
};
