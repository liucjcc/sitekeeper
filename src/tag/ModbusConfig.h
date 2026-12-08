#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "control/ControlConfig.h"

// 配置文件可选字段与默认值（只写非默认值即可）：
//   port     enable(true)  poll_interval_ms(1000，最小 50)  timeout_ms(0 = libmodbus 默认)
//            states_register(0)
//   channel  name("")  label("")  仅显示用
//   block    description("")  仅显示用
//   register length(按 type 推导)  byte_order(none；32 位类型先查 preset)
//            decimals(float 缺省 5，其他类型 0)  unit("")  bits(无)  transform(none)
//   alarm    根级报警规则数组（见 AlarmRuleConfig）：name / tag(点位全名) / condition 必填，
//            label("") enable(true) delay(5) code(启用规则必填，1..999999 全局唯一)。condition 二选一：
//            {"type":"limit","max":X}（value>X 报高）、{"type":"limit","min":X}（value<X 报低），
//            同一条只能写 max 或 min 之一；{"type":"status","value":0|1}（位点位=1 报高 / =0 报低）。
//            delay 为延时确认秒数（0~600，0=立即）：条件持续满足满 delay 才报警，恢复立即。
//            可选 linkage {do_no, target(true), restore(true)}：报警期间纠偏 DO，恢复按 restore 复位
//   control  model(""：默认 8 路；ZQWL-IO-CN1R4 = 4 路)
//            di_poll_interval_ms(1000)  confirm_poll_interval_ms(150)
//            manual_override_ms(600000：人工优先窗口，0=关闭；人工命令写成功后开窗)
//   DO 通道  power_on("off"：上电恢复 off/on/last)
//            nc(false：常闭接线；全链路统一逻辑语义，物理线圈值 = 逻辑 XOR nc，仅 ControlLoop 换算)
//            status{"1","0"}（值 1/0 的显示文本，可空）
//            confirm{di,status}（反馈 DI 路号与 DO 开时期的期望状态 on/off；
//            可省略 = 无反馈）  confirm_timeout_ms(5000)
//   DI 通道  status{"1","0"}（值 1/0 的显示文本，可空）
//   formulas 边缘计算公式：name / expression / inputs 必填，
//            label / unit / decimals(2) 可选；inputs 把变量名映射到点位名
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

struct RegisterConfig {
    int             offset = 0;      // 相对 BlockConfig::start_addr
    int             length = 1;      // 占用寄存器数（解析时由 type 推导：16 位=1，32 位/float=2）
    std::string     name;            // 英文标识
    std::string     label;           // 中文显示名（可空）
    RegValueType    type = RegValueType::Unknown;
    ByteOrder32     byte_order = ByteOrder32::None;
    int             decimals = 0;    // 小数位；未配置时 float 默认 5，其他类型 0
    std::string     unit;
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

// 报警条件：阈值（max 或 min 二选一）或位状态（监控电平 0/1）
struct AlarmCondition {
    enum class Type : uint8_t { Limit = 0, Status };
    Type   type = Type::Limit;
    bool   has_max = false;         // limit：value > max 报高
    bool   has_min = false;         // limit：value < min 报低
    double max_value = 0.0;
    double min_value = 0.0;
    int    value = -1;              // status：报警电平 0 或 1
};

// 联动动作：报警期间纠偏 DO，恢复时按 restore 复位
struct LinkageAction {
    int  do_no = -1;                // 动作 DO 通道号 0..7
    bool target = true;             // 触发时写入的 DO 值
    bool restore = true;            // 恢复后写反向值复位
};

// 报警规则：根级 alarm 数组一条 = 监控点位 + 条件 + 可选联动。
// tag 为点位全名（reg.name / reg.name.bit_name / 计算点公式名），
// 启动时由 AlarmEvaluator 解析成点位 id，名字写错直接报配置错误。
struct AlarmRuleConfig {
    int            code = 0;        // 报警码（上位机识别用；启用规则必填且全局唯一）
    std::string    name;            // 英文标识（显示/SSE 事件用，全局唯一）
    std::string    label;           // 中文显示名（可空）
    bool           enable = true;
    int            delay = 5;       // 延时确认（秒，0~600）：条件持续满足满该时长才报警；0 = 立即
    std::string    tag;             // 监控点位全名
    AlarmCondition condition;
    bool           has_linkage = false;
    LinkageAction  linkage;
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

inline const std::string& display_name(const AlarmRuleConfig& rule) {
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

// 一个串口（RS232/RS485/TCP-over-serial）
struct PortConfig {
    std::string  port_label;
    bool         enable = true;          // false = 停用：不校验、不编译点位、不启动采集
    std::string  port_name;
    std::string  port_settings;
    int          poll_interval_ms = 1000;
    int          timeout_ms = 0;         // 响应超时；0 = libmodbus 默认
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
     * @brief 报警规则列表（根级 alarm）。
     */
    const std::vector<AlarmRuleConfig>& alarm_rules() const { return alarm_rules_; }

    /**
     * @brief 边缘计算公式列表。
     */
    const std::vector<FormulaConfig>& formulas() const { return formulas_; }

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
    std::vector<AlarmRuleConfig> alarm_rules_;
    std::vector<FormulaConfig> formulas_;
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
