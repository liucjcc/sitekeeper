#include "tag/ModbusConfig.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "bus/ModbusClient.h"

using json = nlohmann::json;

namespace {

bool read_json_file(const std::string& path, json& out, std::string& error) {
    std::ifstream in(path);
    if (!in.is_open()) {
        error = "无法打开配置文件: " + path;
        return false;
    }
    try {
        in >> out;
    } catch (const std::exception& e) {
        error = std::string("JSON 解析失败: ") + e.what();
        return false;
    }
    return true;
}

bool reg_type_from_string(const std::string& s, RegValueType& t) {
    if (s == "bool")        t = RegValueType::Bool;
    else if (s == "int16")  t = RegValueType::Int16;
    else if (s == "uint16") t = RegValueType::Uint16;
    else if (s == "int32")  t = RegValueType::Int32;
    else if (s == "uint32") t = RegValueType::Uint32;
    else if (s == "float")  t = RegValueType::Float;
    else return false;
    return true;
}

int type_register_width(RegValueType type) {
    switch (type) {
    case RegValueType::Int32:
    case RegValueType::Uint32:
    case RegValueType::Float:
        return 2;
    default:
        return 1;
    }
}

bool byte_order_from_string(const std::string& s,
                            const std::map<std::string, ByteOrder32>& presets,
                            ByteOrder32& bo) {
    if (s == "none")      bo = ByteOrder32::None;
    else if (s == "ABCD") bo = ByteOrder32::ABCD;
    else if (s == "BADC") bo = ByteOrder32::BADC;
    else if (s == "CDAB") bo = ByteOrder32::CDAB;
    else if (s == "DCBA") bo = ByteOrder32::DCBA;
    else {
        auto it = presets.find(s);
        if (it == presets.end()) return false;
        bo = it->second;
    }
    return true;
}

bool transform_type_from_string(const std::string& s, TransformType& t) {
    if (s == "none")    t = TransformType::None;
    else if (s == "formula") t = TransformType::Formula;
    else if (s == "bcd")     t = TransformType::BCD;
    else return false;
    return true;
}

bool parse_register(const json& jr,
                    const std::map<std::string, ByteOrder32>& presets,
                    RegisterConfig& reg, std::string& error, const std::string& where) {
    if (!jr.is_object()) {
        error = where + ": register 必须是对象";
        return false;
    }
    if (!jr.contains("offset") || !jr["offset"].is_number_integer()) {
        error = where + ": register 缺少必填字段 'offset'";
        return false;
    }
    reg.offset = jr["offset"].get<int>();
    reg.name = jr.value("name", std::string());
    reg.label = jr.value("label", std::string());
    reg.unit = jr.value("unit", std::string());

    const std::string type = jr.value("type", std::string());
    if (!reg_type_from_string(type, reg.type)) {
        error = where + ": 未知类型 '" + type + "'";
        return false;
    }
    reg.length = type_register_width(reg.type);
    const int default_decimals =
        (reg.type == RegValueType::Float) ? 5 : 0;
    reg.decimals = jr.value("decimals", default_decimals);

    const std::string bo = jr.value("byte_order", std::string("none"));
    if (!byte_order_from_string(bo, presets, reg.byte_order)) {
        error = where + ": 未知 byte_order '" + bo + "'";
        return false;
    }
    // 未显式指定字节序时启用 preset 默认：类型键（INT32/UINT32/FLOAT）→ default。
    // byte_order 只影响 32 位解码，16 位/位点位不参与。
    if (reg.byte_order == ByteOrder32::None) {
        const char* type_key = nullptr;
        switch (reg.type) {
        case RegValueType::Int32:  type_key = "INT32";  break;
        case RegValueType::Uint32: type_key = "UINT32"; break;
        case RegValueType::Float:  type_key = "FLOAT";  break;
        default: break;
        }
        if (type_key != nullptr) {
            auto it = presets.find(type_key);
            if (it == presets.end()) it = presets.find("default");
            if (it != presets.end()) reg.byte_order = it->second;
        }
    }

    if (jr.contains("bits")) {
        if (!jr["bits"].is_array()) {
            error = where + ": 'bits' 必须是数组";
            return false;
        }
        for (const auto& jb : jr["bits"]) {
            if (!jb.contains("bit") || !jb["bit"].is_number_integer()) {
                error = where + ": bit 定义缺少 'bit' 字段";
                return false;
            }
            BitConfig bit;
            bit.bit = jb["bit"].get<int>();
            bit.name = jb.value("name", std::string());
            bit.label = jb.value("label", std::string());
            reg.bits.push_back(bit);
        }
    }

    if (jr.contains("transform")) {
        const auto& jt = jr["transform"];
        const std::string tt = jt.value("type", std::string("none"));
        if (!transform_type_from_string(tt, reg.transform.type)) {
            error = where + ": 未知 transform.type '" + tt + "'";
            return false;
        }
        reg.transform.expression = jt.value("expression", std::string());
        reg.transform.bcd_digits = jt.value("bcd_digits", 0);
    }
    return true;
}

bool parse_block(const json& jb,
                 const std::map<std::string, ByteOrder32>& presets,
                 BlockConfig& blk, std::string& error, const std::string& where) {
    if (!jb.is_object()) {
        error = where + ": block 必须是对象";
        return false;
    }
    if (!jb.contains("start_addr") || !jb["start_addr"].is_number_integer()) {
        error = where + ": block 缺少必填字段 'start_addr'";
        return false;
    }
    if (!jb.contains("length") || !jb["length"].is_number_integer()) {
        error = where + ": block 缺少必填字段 'length'";
        return false;
    }
    blk.start_addr = jb["start_addr"].get<int>();
    blk.length = jb["length"].get<int>();
    blk.description = jb.value("description", std::string());

    if (!jb.contains("registers") || !jb["registers"].is_array()) {
        error = where + ": block 缺少 'registers' 数组";
        return false;
    }
    int idx = 0;
    for (const auto& jr : jb["registers"]) {
        RegisterConfig reg;
        std::string rwhere = where + ".registers[" + std::to_string(idx) + "]";
        if (!parse_register(jr, presets, reg, error, rwhere)) return false;
        blk.registers.push_back(reg);
        ++idx;
    }
    return true;
}

bool parse_channel(const json& jc,
                   const std::map<std::string, ByteOrder32>& presets,
                   ChannelConfig& ch, std::string& error, const std::string& where) {
    if (!jc.is_object()) {
        error = where + ": channel 必须是对象";
        return false;
    }
    ch.name = jc.value("name", std::string());
    ch.label = jc.value("label", std::string());
    ch.slave_id = jc.value("slave_id", -1);

    if (jc.contains("blocks")) {
        if (!jc["blocks"].is_array()) {
            error = where + ": 'blocks' 必须是数组";
            return false;
        }
        int idx = 0;
        for (const auto& jb : jc["blocks"]) {
            BlockConfig blk;
            std::string bwhere = where + ".blocks[" + std::to_string(idx) + "]";
            if (!parse_block(jb, presets, blk, error, bwhere)) return false;
            ch.blocks.push_back(blk);
            ++idx;
        }
    }
    return true;
}

bool parse_port(const json& jp,
                const std::map<std::string, ByteOrder32>& presets,
                PortConfig& port, std::string& error, const std::string& where) {
    if (!jp.is_object()) {
        error = where + ": port 必须是对象";
        return false;
    }
    port.port_label = jp.value("port_label", std::string());
    port.enable = jp.value("enable", true);
    port.port_name = jp.value("port_name", std::string());
    port.port_settings = jp.value("port_settings", std::string());
    port.poll_interval_ms = jp.value("poll_interval_ms", 1000);
    port.timeout_ms = jp.value("timeout_ms", 0);
    port.states_register = static_cast<int16_t>(jp.value("states_register", 0));

    if (!jp.contains("channels") || !jp["channels"].is_array()) {
        error = where + ": port 缺少 'channels' 数组";
        return false;
    }
    int idx = 0;
    for (const auto& jc : jp["channels"]) {
        ChannelConfig ch;
        std::string cwhere = where + ".channels[" + std::to_string(idx) + "]";
        if (!parse_channel(jc, presets, ch, error, cwhere)) return false;
        port.channels.push_back(ch);
        ++idx;
    }
    return true;
}

bool parse_control(const json& jc, ControlConfig& out, std::string& error) {
    if (!jc.is_object()) {
        error = "control 必须是对象";
        return false;
    }
    out.model = jc.value("model", std::string());
    out.port_label = jc.value("port_label", std::string());
    out.port_name = jc.value("port_name", std::string());
    out.port_settings = jc.value("port_settings", std::string());
    out.slave_id = jc.value("slave_id", -1);
    out.do_start_addr = jc.value("do_start_addr", 0);
    out.di_start_addr = jc.value("di_start_addr", 0);
    out.di_poll_interval_ms = jc.value("di_poll_interval_ms", 1000);
    out.confirm_poll_interval_ms = jc.value("confirm_poll_interval_ms", 150);
    out.manual_override_ms = jc.value("manual_override_ms", 600000);

    if (jc.contains("do_channels")) {
        if (!jc["do_channels"].is_array()) {
            error = "control.do_channels 必须是数组";
            return false;
        }
        int idx = 0;
        for (const auto& jd : jc["do_channels"]) {
            std::string where = "control.do_channels[" + std::to_string(idx) + "]";
            if (!jd.contains("do_no") || !jd["do_no"].is_number_integer()) {
                error = where + ": 缺少必填字段 'do_no'";
                return false;
            }
            DOChannelConfig dc;
            dc.do_no = static_cast<uint8_t>(jd["do_no"].get<int>());
            dc.name = jd.value("name", std::string());
            dc.label = jd.value("label", std::string());
            dc.power_on = jd.value("power_on", std::string("off"));
            if (dc.power_on != "off" && dc.power_on != "on" && dc.power_on != "last") {
                error = where + ": power_on 须为 off/on/last";
                return false;
            }
            dc.nc = jd.value("nc", false);
            if (jd.contains("confirm")) {
                const auto& jc_confirm = jd["confirm"];
                if (!jc_confirm.is_object() || !jc_confirm.contains("di") ||
                    !jc_confirm["di"].is_number_integer() || !jc_confirm.contains("status") ||
                    !jc_confirm["status"].is_string()) {
                    error = where + ": confirm 须为 {\"di\":<路号>,\"status\":\"on|off\"}";
                    return false;
                }
                const std::string confirm_status =
                    jc_confirm["status"].get<std::string>();
                if (confirm_status != "on" && confirm_status != "off") {
                    error = where + ": confirm.status 须为 on/off";
                    return false;
                }
                dc.confirm_di = jc_confirm["di"].get<int>();
                dc.confirm_value = (confirm_status == "on") ? 1 : 0;
            }
            dc.confirm_timeout_ms = jd.value("confirm_timeout_ms", 5000);
            if (jd.contains("status") && jd["status"].is_object()) {
                dc.on_text = jd["status"].value("1", std::string());
                dc.off_text = jd["status"].value("0", std::string());
            }
            out.do_channels.push_back(dc);
            ++idx;
        }
    }

    if (jc.contains("di_channels")) {
        if (!jc["di_channels"].is_array()) {
            error = "control.di_channels 必须是数组";
            return false;
        }
        int idx = 0;
        for (const auto& jd : jc["di_channels"]) {
            std::string where = "control.di_channels[" + std::to_string(idx) + "]";
            if (!jd.contains("di_no") || !jd["di_no"].is_number_integer()) {
                error = where + ": 缺少必填字段 'di_no'";
                return false;
            }
            DIChannelConfig dc;
            dc.di_no = static_cast<uint8_t>(jd["di_no"].get<int>());
            dc.name = jd.value("name", std::string());
            dc.label = jd.value("label", std::string());
            if (jd.contains("status") && jd["status"].is_object()) {
                dc.on_text = jd["status"].value("1", std::string());
                dc.off_text = jd["status"].value("0", std::string());
            }
            out.di_channels.push_back(dc);
            ++idx;
        }
    }
    return true;
}

bool parse_alarm_rules(const json& ja, std::vector<AlarmRuleConfig>& out,
                       std::string& error) {
    if (!ja.is_array()) {
        error = "alarm 必须是数组";
        return false;
    }
    int idx = 0;
    for (const auto& jr : ja) {
        const std::string where = "alarm[" + std::to_string(idx) + "]";
        if (!jr.is_object()) {
            error = where + ": 报警规则必须是对象";
            return false;
        }
        AlarmRuleConfig rule;
        rule.name = jr.value("name", std::string());
        rule.label = jr.value("label", std::string());
        rule.enable = jr.value("enable", true);
        rule.tag = jr.value("tag", std::string());
        if (jr.contains("code")) {
            if (!jr["code"].is_number_integer()) {
                error = where + ": code 必须是整数";
                return false;
            }
            rule.code = jr["code"].get<int>();
        }
        if (jr.contains("delay")) {
            if (!jr["delay"].is_number_integer()) {
                error = where + ": delay 必须是整数（秒）";
                return false;
            }
            rule.delay = jr["delay"].get<int>();
        }

        if (!jr.contains("condition") || !jr["condition"].is_object()) {
            error = where + ": 缺少必填字段 'condition' 对象";
            return false;
        }
        const auto& jc = jr["condition"];
        const std::string ctype = jc.value("type", std::string());
        if (ctype == "limit") {
            rule.condition.type = AlarmCondition::Type::Limit;
            const bool has_max = jc.contains("max");
            const bool has_min = jc.contains("min");
            if (has_max == has_min) {
                error = where + ": limit 条件须且只能配置 max 或 min 之一";
                return false;
            }
            if (has_max && !jc["max"].is_number()) {
                error = where + ": condition.max 必须是数字";
                return false;
            }
            if (has_min && !jc["min"].is_number()) {
                error = where + ": condition.min 必须是数字";
                return false;
            }
            rule.condition.has_max = has_max;
            rule.condition.has_min = has_min;
            rule.condition.max_value = has_max ? jc["max"].get<double>() : 0.0;
            rule.condition.min_value = has_min ? jc["min"].get<double>() : 0.0;
        } else if (ctype == "status") {
            rule.condition.type = AlarmCondition::Type::Status;
            const int value = jc.value("value", -1);
            if (value != 0 && value != 1) {
                error = where + ": status 条件的 value 须为 0 或 1";
                return false;
            }
            rule.condition.value = value;
        } else {
            error = where + ": 未知 condition.type '" + ctype + "'（limit/status）";
            return false;
        }

        if (jr.contains("linkage")) {
            const auto& jl = jr["linkage"];
            if (!jl.is_object()) {
                error = where + ": 'linkage' 必须是对象";
                return false;
            }
            if (!jl.contains("do_no") || !jl["do_no"].is_number_integer()) {
                error = where + ": linkage 缺少必填字段 'do_no'";
                return false;
            }
            rule.has_linkage = true;
            rule.linkage.do_no = jl["do_no"].get<int>();
            rule.linkage.target = true;
            if (jl.contains("target")) {
                const auto& v = jl["target"];
                if (v.is_boolean()) {
                    rule.linkage.target = v.get<bool>();
                } else if (v.is_number_integer() &&
                           (v.get<int>() == 0 || v.get<int>() == 1)) {
                    rule.linkage.target = v.get<int>() != 0;
                } else {
                    error = where + ": linkage.target 须为布尔值或 0/1";
                    return false;
                }
            }
            rule.linkage.restore = true;
            if (jl.contains("restore")) {
                const auto& v = jl["restore"];
                if (v.is_boolean()) {
                    rule.linkage.restore = v.get<bool>();
                } else if (v.is_number_integer() &&
                           (v.get<int>() == 0 || v.get<int>() == 1)) {
                    rule.linkage.restore = v.get<int>() != 0;
                } else {
                    error = where + ": linkage.restore 须为布尔值或 0/1";
                    return false;
                }
            }
        }

        out.push_back(rule);
        ++idx;
    }
    return true;
}

bool parse_formulas(const json& jf, std::vector<FormulaConfig>& out, std::string& error) {
    if (!jf.is_array()) {
        error = "formulas 必须是数组";
        return false;
    }
    int idx = 0;
    for (const auto& jr : jf) {
        const std::string where = "formulas[" + std::to_string(idx) + "]";
        if (!jr.is_object()) {
            error = where + ": 公式必须是对象";
            return false;
        }
        FormulaConfig formula;
        formula.name = jr.value("name", std::string());
        formula.label = jr.value("label", std::string());
        formula.expression = jr.value("expression", std::string());
        formula.unit = jr.value("unit", std::string());
        formula.decimals = jr.value("decimals", 2);
        if (jr.contains("inputs")) {
            const auto& ji = jr["inputs"];
            if (!ji.is_object()) {
                error = where + ": inputs 必须是对象";
                return false;
            }
            for (auto it = ji.begin(); it != ji.end(); ++it) {
                if (!it.value().is_string()) {
                    error = where + ": inputs['" + it.key() + "'] 必须是点位名字符串";
                    return false;
                }
                formula.inputs.emplace_back(it.key(), it.value().get<std::string>());
            }
        }
        out.push_back(formula);
        ++idx;
    }
    return true;
}

}

bool ModbusConfig::load_config(const std::string& filepath, std::string& error) {
    error.clear();
    ports_.clear();
    byte_order_presets_.clear();
    control_ = ControlConfig();
    has_control_ = false;
    alarm_rules_.clear();
    formulas_.clear();

    json root;
    if (!read_json_file(filepath, root, error)) return false;

    try {
        if (!root.is_object()) {
            error = "配置根节点必须是对象";
            return false;
        }

        if (root.contains("byte_order_presets")) {
            const auto& jpresets = root["byte_order_presets"];
            if (!jpresets.is_object()) {
                error = "byte_order_presets 必须是对象";
                return false;
            }
            for (auto it = jpresets.begin(); it != jpresets.end(); ++it) {
                ByteOrder32 bo = ByteOrder32::None;
                if (!byte_order_from_string(it.value().get<std::string>(), {}, bo) ||
                    bo == ByteOrder32::None) {
                    error = "byte_order_presets: 预设 '" + it.key() + "' 的值非法";
                    return false;
                }
                byte_order_presets_[it.key()] = bo;
            }
        }

        if (!root.contains("ports") || !root["ports"].is_array() || root["ports"].empty()) {
            error = "根节点: 'ports' 必须是非空数组";
            return false;
        }
        int pidx = 0;
        for (const auto& jp : root["ports"]) {
            PortConfig port;
            std::string where = "ports[" + std::to_string(pidx) + "]";
            if (!parse_port(jp, byte_order_presets_, port, error, where)) return false;
            ports_.push_back(port);
            ++pidx;
        }

        int next_id = 1;
        for (auto& port : ports_) {
            for (auto& ch : port.channels) {
                ch.id = next_id++;
            }
        }

        if (root.contains("control")) {
            if (!parse_control(root["control"], control_, error)) return false;
            has_control_ = true;
        }

        if (root.contains("alarm")) {
            if (!parse_alarm_rules(root["alarm"], alarm_rules_, error)) return false;
        }

        if (root.contains("formulas")) {
            if (!parse_formulas(root["formulas"], formulas_, error)) return false;
        }
    } catch (const std::exception& e) {
        error = std::string("配置字段类型错误: ") + e.what();
        return false;
    }

    return validate(error);
}

bool ModbusConfig::validate(std::string& error) const {
    std::set<std::string> port_labels;

    for (const auto& port : ports_) {
        if (port.port_label.empty()) {
            error = "port_label 不能为空";
            return false;
        }
        if (!port_labels.insert(port.port_label).second) {
            error = "port_label 重复: " + port.port_label;
            return false;
        }
        if (!port.enable) {
            // 停用端口跳过设备参数校验
            continue;
        }
        if (port.port_name.empty()) {
            error = "端口 " + port.port_label + ": port_name 不能为空";
            return false;
        }
        if (port.poll_interval_ms < 50) {
            error = "端口 " + port.port_label +
                    ": poll_interval_ms 必须 ≥ 50（防止总线满负荷）";
            return false;
        }
        if (port.timeout_ms < 0 || port.timeout_ms > 60000) {
            error = "端口 " + port.port_label +
                    ": timeout_ms 须在 0~60000（0 = libmodbus 默认）";
            return false;
        }
        if (port.port_settings.empty()) {
            error = "端口 " + port.port_label +
                    ": port_settings 为空（TCP 填 \"tcp\"，RTU 填 \"9600,8,N,1\" 形式）";
            return false;
        }
        if (port.port_settings == "tcp") {
            const std::size_t pos = port.port_name.rfind(':');
            bool ok = pos != std::string::npos && pos != 0 &&
                      pos + 1 < port.port_name.size();
            if (ok) {
                const std::string port_text = port.port_name.substr(pos + 1);
                char* end = nullptr;
                const long value = std::strtol(port_text.c_str(), &end, 10);
                ok = end != port_text.c_str() && *end == '\0' &&
                     value > 0 && value <= 65535;
            }
            if (!ok) {
                error = "端口 " + port.port_label + ": TCP 地址非法 '" +
                        port.port_name + "'（须为 host:port）";
                return false;
            }
        } else {
            SerialSettings settings;
            if (!ModbusClient::parse_serial_settings(port.port_settings, settings) ||
                !settings.valid) {
                error = "端口 " + port.port_label + ": 串口参数非法 '" +
                        port.port_settings + "'" +
                        (settings.error.empty() ? "" : "（" + settings.error + "）");
                return false;
            }
        }

        for (const auto& ch : port.channels) {
            const std::string cwhere =
                "端口 " + port.port_label + " 通道 " + std::to_string(ch.id);
            if (ch.slave_id < 0 || ch.slave_id > 247) {
                error = cwhere + ": slave_id 须在 0..247（0 = 广播地址，读取无应答）";
                return false;
            }
            if (ch.slave_id == 0) {
                std::cerr << "警告: " << cwhere
                          << " 的 slave_id = 0（Modbus 广播地址），RTU 从站不应答读取\n";
            }

            for (const auto& blk : ch.blocks) {
                if (blk.start_addr < 0 || blk.length <= 0) {
                    error = cwhere + ": block 的 start_addr/length 非法";
                    return false;
                }
                if (blk.length > 125) {
                    error = cwhere + ": block.length 超过单次读取上限 125";
                    return false;
                }
                if (blk.start_addr + blk.length - 1 > 0xFFFF) {
                    error = cwhere + ": block 地址越界（start_addr + length - 1 超过 65535）";
                    return false;
                }
                for (const auto& reg : blk.registers) {
                    const std::string rwhere =
                        cwhere + " 寄存器 '" + reg.name + "'";
                    if (reg.offset < 0) {
                        error = rwhere + ": offset 非法";
                        return false;
                    }
                    if (reg.offset + reg.length > blk.length) {
                        error = rwhere + ": 超出 block 地址范围";
                        return false;
                    }
                    if (reg.type == RegValueType::Unknown) {
                        error = rwhere + ": 缺少 type";
                        return false;
                    }
                }
            }
        }
    }

    // 数值类型宽度与位定义检查单独一轮，便于读
    for (const auto& port : ports_) {
        if (!port.enable) continue;
        for (const auto& ch : port.channels) {
            for (const auto& blk : ch.blocks) {
                for (const auto& reg : blk.registers) {
                    const std::string rwhere =
                        "端口 " + port.port_label + " 通道 " + std::to_string(ch.id) +
                        " 寄存器 '" + reg.name + "'";

                    if (!reg.bits.empty()) {
                        if (reg.type == RegValueType::Float) {
                            error = rwhere + ": float 不支持 bits";
                            return false;
                        }
                        for (const auto& b : reg.bits) {
                            if (b.bit < 0 || b.bit >= 16 * reg.length) {
                                error = rwhere + ": bit 越界";
                                return false;
                            }
                        }
                    }

                    if (reg.transform.type == TransformType::Formula &&
                        reg.transform.expression.empty()) {
                        error = rwhere + ": formula 表达式为空";
                        return false;
                    }
                    if (reg.transform.type == TransformType::BCD) {
                        if (reg.type == RegValueType::Float ||
                            reg.type == RegValueType::Bool) {
                            error = rwhere + ": BCD 仅支持整数类型";
                            return false;
                        }
                        if (reg.transform.bcd_digits <= 0 ||
                            reg.transform.bcd_digits > 4 * reg.length) {
                            error = rwhere + ": bcd_digits 非法";
                            return false;
                        }
                    }
                }
            }
        }
    }

    if (has_control_) {
        if (control_.port_label.empty()) {
            error = "control: port_label 不能为空";
            return false;
        }
        if (control_.port_name.empty()) {
            error = "control: port_name 不能为空";
            return false;
        }
        if (!control_.model.empty() && control_.model != "ZQWL-IO-CN1R4") {
            error = "control: 未知模块型号 '" + control_.model +
                    "'（留空 = 默认 8 路，支持: ZQWL-IO-CN1R4）";
            return false;
        }
        if (control_.slave_id < 0 || control_.slave_id > 247) {
            error = "control: slave_id 须在 0..247（0 = 广播地址，写入广播且读取无应答）";
            return false;
        }
        if (control_.slave_id == 0) {
            std::cerr << "警告: control 的 slave_id = 0（Modbus 广播地址），"
                         "写入将广播到所有从站且读取无应答\n";
        }
        if (control_.do_start_addr < 0 || control_.di_start_addr < 0) {
            error = "control: do_start_addr/di_start_addr 不能为负";
            return false;
        }
        if (control_.manual_override_ms < 0) {
            error = "control: manual_override_ms 不能为负";
            return false;
        }
        if (control_.do_channels.empty() && control_.di_channels.empty()) {
            error = "control: do_channels 和 di_channels 不能同时为空";
            return false;
        }

        std::set<int> di_nos;
        for (const auto& d : control_.di_channels) {
            if (d.di_no > 7) {
                error = "control: di_no 超出 0~7 范围";
                return false;
            }
            if (!di_nos.insert(d.di_no).second) {
                error = "control: di_no 重复: " + std::to_string(d.di_no);
                return false;
            }
        }
        std::set<int> do_nos;
        for (const auto& d : control_.do_channels) {
            if (d.do_no > 7) {
                error = "control: do_no 超出 0~7 范围";
                return false;
            }
            if (!do_nos.insert(d.do_no).second) {
                error = "control: do_no 重复: " + std::to_string(d.do_no);
                return false;
            }
            if (d.confirm_di >= 0) {
                if (d.confirm_di > 7) {
                    error = "control: confirm_di 超出 0~7 范围";
                    return false;
                }
                if (di_nos.find(d.confirm_di) == di_nos.end()) {
                    error = "control: do_no " + std::to_string(d.do_no) +
                            " 的 confirm_di 未在 di_channels 中定义";
                    return false;
                }
            }
            if (d.confirm_timeout_ms <= 0) {
                error = "control: confirm_timeout_ms 必须大于 0";
                return false;
            }
        }
    }

    std::set<std::string> alarm_rule_names;
    std::set<int> alarm_codes;
    std::map<int, bool> alarm_do_targets;   // do_no -> 联动目标值（加载期冲突检查）
    for (const auto& rule : alarm_rules_) {
        if (rule.name.empty()) {
            error = "alarm: 规则 name 不能为空";
            return false;
        }
        if (!alarm_rule_names.insert(rule.name).second) {
            error = "alarm: 规则 name 重复: " + rule.name;
            return false;
        }
        if (!rule.enable) continue;
        const std::string rwhere = "alarm 规则 '" + display_name(rule) + "'";
        if (rule.code < 1 || rule.code > 999999) {
            error = rwhere + ": 启用规则必须配置 code（1..999999）";
            return false;
        }
        if (rule.delay < 0 || rule.delay > 600) {
            error = rwhere + ": delay 超出 0~600 秒范围";
            return false;
        }
        if (!alarm_codes.insert(rule.code).second) {
            error = rwhere + ": code 重复: " + std::to_string(rule.code);
            return false;
        }
        if (rule.tag.empty()) {
            error = rwhere + ": 缺少 'tag'";
            return false;
        }
        if (rule.has_linkage) {
            if (!has_control_) {
                error = rwhere + ": 配置了联动但没有 control 段";
                return false;
            }
            if (rule.linkage.do_no < 0 || rule.linkage.do_no > 7) {
                error = rwhere + ": linkage.do_no 超出 0~7 范围";
                return false;
            }
            bool do_defined = false;
            for (const auto& d : control_.do_channels) {
                if (d.do_no == rule.linkage.do_no) {
                    do_defined = true;
                    break;
                }
            }
            if (!do_defined) {
                error = rwhere + ": linkage.do_no " +
                        std::to_string(rule.linkage.do_no) +
                        " 未在 control.do_channels 中定义";
                return false;
            }
            const auto existing = alarm_do_targets.find(rule.linkage.do_no);
            if (existing != alarm_do_targets.end()) {
                if (existing->second != rule.linkage.target) {
                    error = rwhere + ": DO" +
                            std::to_string(rule.linkage.do_no) +
                            " 已被其他规则以相反目标值联动，动作会相互覆盖";
                    return false;
                }
                std::cerr << "警告: " << rwhere << ": DO" << rule.linkage.do_no
                          << " 被多条报警规则联动使用（目标值相同）\n";
            } else {
                alarm_do_targets[rule.linkage.do_no] = rule.linkage.target;
            }
        }
    }

    std::set<std::string> formula_names;
    for (std::size_t i = 0; i < formulas_.size(); ++i) {
        const FormulaConfig& formula = formulas_[i];
        const std::string fwhere = "formulas[" + std::to_string(i) + "]";
        if (formula.name.empty()) {
            error = fwhere + ": name 不能为空";
            return false;
        }
        if (!formula_names.insert(formula.name).second) {
            error = "公式 name 重复: " + formula.name;
            return false;
        }
        if (formula.expression.empty()) {
            error = fwhere + ": expression 不能为空";
            return false;
        }
        if (formula.inputs.empty()) {
            error = fwhere + ": inputs 不能为空";
            return false;
        }
        std::set<std::string> vars;
        for (const auto& input : formula.inputs) {
            if (input.first.empty()) {
                error = fwhere + ": inputs 变量名不能为空";
                return false;
            }
            if (!vars.insert(input.first).second) {
                error = fwhere + ": inputs 变量重复: " + input.first;
                return false;
            }
            if (input.second.empty()) {
                error = fwhere + ": inputs['" + input.first + "'] 点位名不能为空";
                return false;
            }
        }
    }

    return true;
}

const PortConfig* ModbusConfig::find_port(const std::string& port_label) const {
    for (const auto& port : ports_) {
        if (port.port_label == port_label) return &port;
    }
    return nullptr;
}

const ChannelConfig* ModbusConfig::find_channel(int channel_id) const {
    for (const auto& port : ports_) {
        for (const auto& ch : port.channels) {
            if (ch.id == channel_id) return &ch;
        }
    }
    return nullptr;
}

void ModbusConfig::print_config() const {
    std::cout << "== ModbusConfig ==" << std::endl;
    for (const auto& port : ports_) {
        std::cout << "Port " << port.port_label;
        if (!port.enable) std::cout << " [disabled]";
        std::cout << " (" << port.port_name
                  << ", " << port.port_settings
                  << ", poll=" << port.poll_interval_ms << "ms)" << std::endl;
        for (const auto& ch : port.channels) {
            std::cout << "  Channel " << ch.id << " " << display_name(ch)
                      << " slave=" << ch.slave_id << std::endl;
            for (const auto& blk : ch.blocks) {
                std::cout << "    Block @" << blk.start_addr
                          << " len=" << blk.length;
                if (!blk.description.empty()) std::cout << " (" << blk.description << ")";
                std::cout << std::endl;
                for (const auto& reg : blk.registers) {
                    std::cout << "      +" << reg.offset << " " << display_name(reg)
                              << " : " << value_type_to_string(reg.type);
                    if (!reg.bits.empty()) std::cout << " bits=" << reg.bits.size();
                    if (reg.transform.type == TransformType::Formula)
                        std::cout << " formula=" << reg.transform.expression;
                    if (reg.transform.type == TransformType::BCD)
                        std::cout << " bcd=" << reg.transform.bcd_digits;
                    std::cout << std::endl;
                }
            }
        }
    }
    if (has_control_) {
        std::cout << "Control " << control_.port_label << " (" << control_.port_name
                  << ", slave=" << control_.slave_id;
        if (!control_.model.empty()) std::cout << ", model=" << control_.model;
        std::cout << ")" << std::endl;
        std::cout << "  DO: " << control_.do_channels.size()
                  << "  DI: " << control_.di_channels.size() << std::endl;
    }
    if (!alarm_rules_.empty()) {
        std::cout << "Alarm 规则: " << alarm_rules_.size() << " 条" << std::endl;
    }
}

std::string value_type_to_string(RegValueType type) {
    switch (type) {
    case RegValueType::Bool:   return "bool";
    case RegValueType::Int16:  return "int16";
    case RegValueType::Uint16: return "uint16";
    case RegValueType::Int32:  return "int32";
    case RegValueType::Uint32: return "uint32";
    case RegValueType::Float:  return "float";
    default:                   return "unknown";
    }
}

std::string byte_order_to_string(ByteOrder32 bo) {
    switch (bo) {
    case ByteOrder32::ABCD: return "ABCD";
    case ByteOrder32::BADC: return "BADC";
    case ByteOrder32::CDAB: return "CDAB";
    case ByteOrder32::DCBA: return "DCBA";
    default:                return "none";
    }
}
