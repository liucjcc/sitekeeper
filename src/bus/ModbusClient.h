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
    /**
     * @brief 构造客户端（不建立连接）。
     */
    ModbusClient();

    /**
     * @brief 析构：关闭连接并释放底层上下文。
     */
    ~ModbusClient();

    ModbusClient(const ModbusClient&) = delete;
    ModbusClient& operator=(const ModbusClient&) = delete;

    /**
     * @brief 解析 "9600,8,N,1" 形式的串口参数字符串。
     * @param[in]  config   参数串。
     * @param[out] settings 解析结果；失败时 settings.error 为原因。
     * @return 解析成功返回 true。
     */
    static bool parse_serial_settings(const std::string& config, SerialSettings& settings);

    /**
     * @brief 打开 RTU 串口连接。
     * @param[in] device   设备名，如 COM3 或 /dev/ttyUSB0。
     * @param[in] settings 串口参数。
     * @param[in] slave_id 默认从站地址。
     * @return 成功返回 true。
     */
    bool open_rtu(const std::string& device, const SerialSettings& settings, int slave_id);

    /**
     * @brief 打开 Modbus TCP 连接。
     * @param[in] host     主机名或 IP。
     * @param[in] port     TCP 端口。
     * @param[in] slave_id 默认从站地址。
     * @return 成功返回 true。
     */
    bool open_tcp(const std::string& host, int port, int slave_id);

    /**
     * @brief 关闭连接并释放底层上下文。
     */
    void close();

    /**
     * @brief 连接是否已打开。
     */
    bool is_open() const { return ctx_ != nullptr; }

    /**
     * @brief 切换后续请求使用的从站地址。
     * @param[in] slave_id 从站地址。
     * @return 成功返回 true。
     */
    bool set_slave_id(int slave_id);

    /**
     * @brief 设置响应超时（慢设备 / 4G TCP 需要放宽）。
     * @param[in] timeout_ms 超时毫秒数（>0）。
     * @return 成功返回 true。
     */
    bool set_response_timeout(int timeout_ms);

    /**
     * @brief 读保持寄存器（功能码 03）。
     * @param[in]  start_addr 起始寄存器地址。
     * @param[in]  count      读取数量。
     * @param[out] buf        输出缓冲，容量须 >= count。
     * @return 成功返回 true。
     */
    bool read_holding_registers(int start_addr, int count, uint16_t* buf);

    /**
     * @brief 读线圈（功能码 01）。
     * @param[in]  start_addr 起始线圈地址。
     * @param[in]  count      读取数量。
     * @param[out] bits       位输出，每字节 8 位，容量须 >= (count+7)/8。
     * @return 成功返回 true。
     */
    bool read_coils(int start_addr, int count, uint8_t* bits);

    /**
     * @brief 读离散输入（功能码 02）。
     * @param[in]  start_addr 起始地址。
     * @param[in]  count      读取数量。
     * @param[out] bits       位输出，每字节 8 位，容量须 >= (count+7)/8。
     * @return 成功返回 true。
     */
    bool read_discrete_inputs(int start_addr, int count, uint8_t* bits);

    /**
     * @brief 写单个线圈（功能码 05）。
     * @param[in] addr  线圈地址。
     * @param[in] value 写入值。
     * @return 成功返回 true。
     */
    bool write_coil(int addr, bool value);

    /**
     * @brief 写多个线圈（功能码 0F）。
     * @param[in] start_addr 起始线圈地址。
     * @param[in] count      写入数量。
     * @param[in] bits       位输入，每字节 8 位，容量须 >= (count+7)/8。
     * @return 成功返回 true。
     */
    bool write_coils(int start_addr, int count, const uint8_t* bits);

    /**
     * @brief 最近一次失败的错误描述。
     */
    const std::string& get_error() const { return error_; }

    /**
     * @brief 最近一次失败的系统错误码。
     */
    int get_errno() const { return errno_; }

private:
    void* ctx_ = nullptr;
    std::string error_;
    int errno_ = 0;
};
