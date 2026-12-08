#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "control/ControlConfig.h"

// 配置文件可选字段与默认值（只写非默认值即可）：
//   port     enable(true)  poll_interval_ms(1000)  states_register(0)
//   channel  name("")  label("")  仅显示用
//   block    description("")  仅显示用
//   register length(按 type 推导)  byte_order(none；32 位类型先查 preset)
//            decimals(float 缺省 5，其他类型 0)  unit("")  limit(无)  bits(无)  transform(none)
//            alarm(无)：单位状态报警 {"bit":0~15, "edge":"high|low|both"}，
//            仅 int16/uint16，与 limit 互斥；high=变1报警，low=变0报警，
//            both=变1 报 high / 变0 报 low
//   control  model(""：默认 8 路；ZQWL-IO-CN1R4 = 4 路)
//            di_poll_interval_ms(1000)  confirm_poll_interval_ms(150)
//   DO 通道  confirm_di(-1 无反馈)  confirm_value(1)  confirm_timeout_ms(5000)
//   linkage  无（规则 enable(true) target(true) restore(true)）
//   formulas 边缘计算公式：name / expression / inputs 必填，
//            label / unit / decimals(2) 可选；inputs 把变量名映射到点位名
//   console  port(9000)（根节存在即启用）
//   api      port(9100)  token("")  stream_interval_ms(1000，最小 200)  max_clients(2)
//            （根节存在即启用；token 非空时需 Authorization: Bearer 或 ?token=）
//
// 必填字段：
//   port    port_label / port_name / port_settings / channels
//   启用端口的 channel  slave_id
//   block   start_addr / length
//   register offset / type
//   control slave_id；DO/DI 通道 do_no / di_no

enum class RegValueType : uint8_t {
    Unknown = 0,
    Bool,
    Int16,
    Uint16,
    Int32,
    Uint32,
    Float
};

enum class ByteOrder32 : uint8_t { None = 0, ABCD, BADC, CDAB, DCBA };
enum class TransformType : uint8_t { None = 0, Formula, BCD };

struct ValueRange {
    double min_limit = 0.0;
    double max_limit = 0.0;
};

// 状态寄存器内的位定义，一个寄存器可展开出多个点位
struct BitConfig {
    int         bit = 0;
    std::string name;    // 英文标识
    std::string label;   // 中文显示名（可空）
};

struct TransformConfig {
    TransformType type = TransformType::None;
    std::string   expression;   // formula 表达式
    int           bcd_digits = 0;
};

// 单位状态报警：监控寄存器原始值的某一位，按边沿产生事件
struct BitAlarmConfig {
    bool        enable = false;
    int         bit = 0;            // 位号（0~15，仅 16 位整型寄存器）
    std::string edge = "high";      // high=变1报警；low=变0报警；both=两个方向都报警
};

struct RegisterConfig {
    int             offset = 0;      // 相对 BlockConfig::start_addr
    int             length = 1;      // 占用寄存器数（解析时由 type 推导：16 位=1，32 位/float=2）
    std::string     name;            // 英文标识
    std::string     label;           // 中文显示名（可空）
    RegValueType    type = RegValueType::Unknown;
    ByteOrder32     byte_order = ByteOrder32::None;
    int             decimals = 0;    // 小数位；未配置时 float 默认 5，其他类型 0
    std::string     unit;
    bool            has_limit = false;
    ValueRange      limit;
    BitAlarmConfig  alarm;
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
    int         id = 0;              // 运行期编号（加载时按端口→通道顺序自动分配，1 起）
    std::string name;                // 英文标识
    std::string label;               // 中文显示名（可空）
    int         slave_id = -1;       // 从站地址（必填）
    std::vector<BlockConfig> blocks;
};

// 现场联动规则：某点位告警等级 → 控制 DO。
// channel/reg 按 name 引用，加载时（LinkageController::start）解析成 tag id，
// 名字写错或触发点无 limit 会直接报配置错误。
struct LinkageConfig {
    std::string name;                // 英文标识（显示用）
    std::string label;               // 中文显示名（可空）
    bool        enable = true;
    std::string channel;             // 触发点所属通道 name
    std::string reg;                 // 触发点寄存器 name
    bool        high = true;         // true = 高告警触发，false = 低告警触发
    int         do_no = -1;          // 动作 DO 通道号 0..7
    bool        target = true;       // 触发时写入的 DO 值
    bool        restore = true;      // 告警恢复后写反向值复位
};

/**
 * @brief 显示名：优先 label（中文），未配置时回退 name（英文标识）。
 */
inline const std::string& display_name(const ChannelConfig& ch) {
    return ch.label.empty() ? ch.name : ch.label;
}

inline const std::string& display_name(const RegisterConfig& reg) {
    return reg.label.empty() ? reg.name : reg.label;
}

inline const std::string& display_name(const BitConfig& bit) {
    return bit.label.empty() ? bit.name : bit.label;
}

inline const std::string& display_name(const LinkageConfig& rule) {
    return rule.label.empty() ? rule.name : rule.label;
}

// 边缘计算：把多个点位的值按表达式合成一个新点位。
// 点位名与点表一致：整寄存器为 reg.name，位点位为 "reg.name.bit.name"。
struct FormulaConfig {
    std::string name;                                        // 输出点位英文标识（必填，不可与现有点位重名）
    std::string label;                                       // 中文显示名（可空）
    std::string expression;                                  // 公式表达式（必填），如 "x1+x2"
    std::string unit;                                        // 单位（显示用，可空）
    int         decimals = 2;                                // 小数位（显示用）
    std::vector<std::pair<std::string, std::string>> inputs; // (变量名, 点位名)，按配置顺序
};

inline const std::string& display_name(const FormulaConfig& formula) {
    return formula.label.empty() ? formula.name : formula.label;
}


// 内置控制台（TCP 行服务器）：根节存在即启用，v1 单客户端、无密码。
struct ConsoleConfig {
    int port = 9000;                 // 监听端口
};

// 内置 HTTP/SSE API 服务（第三方接入）：根节存在即启用。
// 协议见 docs/设备控制指令设计.md，控制语义与 console ctl 一致。
struct ApiConfig {
    int         port = 9100;                // 监听端口
    std::string token;                      // 访问令牌；空 = 免认证
    int         stream_interval_ms = 1000;  // SSE 推送周期（最小 200）
    int         max_clients = 2;            // SSE 最大并发客户端数（线程池上限 4，实际不超过 3）
};

// 一个串口（RS232/RS485/TCP-over-serial）
struct PortConfig {
    std::string  port_label;
    bool         enable = true;          // false = 停用：不校验、不编译点位、不启动采集
    std::string  port_name;
    std::string  port_settings;
    int          poll_interval_ms = 1000;
    int16_t      states_register = 0;
    std::vector<ChannelConfig> channels;
};

// 配置加载器：启动时读一次 JSON，解析 + 校验。
class ModbusConfig {
public:
    /**
     * @brief 加载并解析 JSON 配置，完成校验。
     * @param[in]  filepath 配置文件路径。
     * @param[out] error    失败原因。
     * @return 成功返回 true。
     */
    bool load_config(const std::string& filepath, std::string& error);

    /**
     * @brief 全部端口配置。
     */
    const std::vector<PortConfig>& ports() const { return ports_; }

    /**
     * @brief control 节配置（未配置时返回默认空对象）。
     */
    const ControlConfig& control() const { return control_; }

    /**
     * @brief 配置中是否存在 control 节。
     */
    bool has_control() const { return has_control_; }

    /**
     * @brief 联动规则列表。
     */
    const std::vector<LinkageConfig>& linkages() const { return linkages_; }

    /**
     * @brief 配置中是否存在联动规则。
     */
    bool has_linkage() const { return !linkages_.empty(); }

    /**
     * @brief 边缘计算公式列表。
     */
    const std::vector<FormulaConfig>& formulas() const { return formulas_; }

    /**
     * @brief console 节配置（未配置时返回默认空对象）。
     */
    const ConsoleConfig& console() const { return console_; }

    /**
     * @brief 配置中是否存在 console 节（存在即启用）。
     */
    bool has_console() const { return has_console_; }

    /**
     * @brief api 节配置（未配置时返回默认空对象）。
     */
    const ApiConfig& api() const { return api_; }

    /**
     * @brief 配置中是否存在 api 节（存在即启用）。
     */
    bool has_api() const { return has_api_; }

    /**
     * @brief 按 port_label 查找端口。
     * @param[in] port_label 端口标签。
     * @return 命中返回指针；不存在返回 nullptr。
     */
    const PortConfig* find_port(const std::string& port_label) const;

    /**
     * @brief 按通道 id 跨端口查找通道。
     * @param[in] channel_id 通道 id。
     * @return 命中返回指针；不存在返回 nullptr。
     */
    const ChannelConfig* find_channel(int channel_id) const;

    /**
     * @brief 打印配置概要（端口/通道/块/寄存器）。
     */
    void print_config() const;

private:
    /**
     * @brief 结构与参数校验（启动时调用一次）。
     * @param[out] error 失败原因。
     * @return 合法返回 true。
     */
    bool validate(std::string& error) const;

    std::map<std::string, ByteOrder32> byte_order_presets_;
    std::vector<PortConfig> ports_;
    ControlConfig control_;
    bool has_control_ = false;
    std::vector<LinkageConfig> linkages_;
    std::vector<FormulaConfig> formulas_;
    ConsoleConfig console_;
    bool has_console_ = false;
    ApiConfig api_;
    bool has_api_ = false;
};

/**
 * @brief 寄存器类型枚举转配置字符串。
 * @param[in] type 寄存器类型。
 * @return 对应字符串（如 "int16"）。
 */
std::string value_type_to_string(RegValueType type);

/**
 * @brief 字节序枚举转字符串。
 * @param[in] bo 字节序。
 * @return 对应字符串（如 "ABCD"）。
 */
std::string byte_order_to_string(ByteOrder32 bo);
