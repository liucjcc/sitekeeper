#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "loop/ControlConfig.h"

enum class RegValueType : uint8_t {
    Unknown = 0,
    Bool,
    Int16,
    Uint16,
    Int32,
    Uint32,
    Float,
    String
};

enum class ByteOrder32 : uint8_t { None = 0, ABCD, BADC, CDAB, DCBA };
enum class StringByteOrder : uint8_t { HighLow = 0, LowHigh };
enum class TransformType : uint8_t { None = 0, Formula, Bcd };

struct ValueRange {
    double min_limit = 0.0;
    double max_limit = 0.0;
};

// 状态寄存器内的位定义，一个寄存器可展开出多个点位
struct BitConfig {
    int         bit = 0;
    std::string name;
};

struct TransformConfig {
    TransformType type = TransformType::None;
    std::string   expression;   // formula 表达式
    int           bcd_digits = 0;
};

struct RegisterConfig {
    int             offset = 0;      // 相对 BlockConfig::start_addr
    int             length = 1;      // 占用寄存器数
    std::string     name;
    RegValueType    type = RegValueType::Unknown;
    ByteOrder32     byte_order = ByteOrder32::None;
    StringByteOrder string_byte_order = StringByteOrder::HighLow;
    int             decimals = 0;
    std::string     unit;
    bool            has_limit = false;
    ValueRange      limit;
    std::vector<BitConfig> bits;
    TransformConfig transform;
};

struct BlockConfig {
    int         start_addr = 0;
    int         length = 0;
    std::string description;
    std::vector<RegisterConfig> registers;
};

struct ChannelConfig {
    int         id = 0;
    std::string name;
    std::string label;
    int         slave_id = -1;       // -1 = 继承所在端口
    std::vector<BlockConfig> blocks;
};

struct GpsConfig {
    int16_t lon_addr = -1;
    int16_t lat_addr = -1;
    int16_t utc_addr = -1;
    int16_t valid_addr = -1;
};

// 一个串口（RS232/RS485/TCP-over-serial）
struct PortConfig {
    std::string  port_label;
    std::string  serial_port;
    std::string  serial_settings;
    int          slave_id = -1;          // 端口默认从站地址
    int          poll_interval_ms = 1000;
    int16_t      states_register = 0;
    GpsConfig    gps;
    std::vector<ChannelConfig> channels;
};

// 配置加载器：启动时读一次 JSON，解析 + 校验 + 继承 resolve。
class ModbusConfig {
public:
    bool load_config(const std::string& filepath, std::string& error);

    const std::vector<PortConfig>& ports() const { return ports_; }
    const ControlConfig& control() const { return control_; }
    bool has_control() const { return has_control_; }
    StringByteOrder string_byte_order() const { return string_byte_order_; }

    const PortConfig* find_port(const std::string& port_label) const;
    const ChannelConfig* find_channel(int channel_id) const;

    void print_config() const;

private:
    void resolve_inheritance();
    bool validate(std::string& error) const;

    StringByteOrder string_byte_order_ = StringByteOrder::HighLow;
    std::map<std::string, ByteOrder32> byte_order_presets_;
    std::vector<PortConfig> ports_;
    ControlConfig control_;
    bool has_control_ = false;
};

std::string value_type_to_string(RegValueType type);
std::string byte_order_to_string(ByteOrder32 bo);
