#include "tag/ModbusConfig.h"

#include <fstream>
#include <iostream>
#include <set>

#include <nlohmann/json.hpp>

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

    if (jr.contains("limit")) {
        const auto& jl = jr["limit"];
        reg.has_limit = true;
        reg.limit.min_limit = jl.value("min_limit", 0.0);
        reg.limit.max_limit = jl.value("max_limit", 0.0);
    }

    if (jr.contains("alarm")) {
        const auto& ja = jr["alarm"];
        if (!ja.is_object()) {
            error = where + ": 'alarm' 必须是对象";
            return false;
        }
        reg.alarm.enable = true;
        reg.alarm.bit = ja.value("bit", -1);
        reg.alarm.edge = ja.value("edge", std::string("high"));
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
            dc.confirm_di = jd.value("confirm_di", -1);
            dc.confirm_value = jd.value("confirm_value", 1);
            dc.confirm_timeout_ms = jd.value("confirm_timeout_ms", 5000);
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
            out.di_channels.push_back(dc);
            ++idx;
        }
    }
    return true;
}

bool parse_console(const json& jc, ConsoleConfig& out, std::string& error) {
    if (!jc.is_object()) {
        error = "console 必须是对象";
        return false;
    }
    out.port = jc.value("port", 9000);
    return true;
}

bool parse_api(const json& ja, ApiConfig& out, std::string& error) {
    if (!ja.is_object()) {
        error = "api 必须是对象";
        return false;
    }
    out.port = ja.value("port", 9100);
    out.token = ja.value("token", std::string());
    out.stream_interval_ms = ja.value("stream_interval_ms", 1000);
    out.max_clients = ja.value("max_clients", 2);
    return true;
}

bool parse_linkage(const json& jl, std::vector<LinkageConfig>& out, std::string& error) {
    if (!jl.is_array()) {
        error = "linkage 必须是数组";
        return false;
    }
    int idx = 0;
    for (const auto& jr : jl) {
        std::string where = "linkage[" + std::to_string(idx) + "]";
        if (!jr.is_object()) {
            error = where + ": linkage 规则必须是对象";
            return false;
        }
        LinkageConfig rule;
        rule.name = jr.value("name", std::string());
        rule.label = jr.value("label", std::string());
        rule.enable = jr.value("enable", true);
        rule.channel = jr.value("channel", std::string());
        rule.reg = jr.value("reg", std::string());

        const std::string level = jr.value("level", std::string());
        if (level == "high")      rule.high = true;
        else if (level == "low")  rule.high = false;
        else {
            error = where + ": level 必须是 'high' 或 'low'";
            return false;
        }

        if (!jr.contains("do_no") || !jr["do_no"].is_number_integer()) {
            error = where + ": 缺少必填字段 'do_no'";
            return false;
        }
        rule.do_no = jr["do_no"].get<int>();
        rule.target = jr.value("target", true);
        rule.restore = jr.value("restore", true);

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
    linkages_.clear();
    formulas_.clear();
    console_ = ConsoleConfig();
    has_console_ = false;
    api_ = ApiConfig();
    has_api_ = false;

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

        if (root.contains("linkage")) {
            if (!parse_linkage(root["linkage"], linkages_, error)) return false;
        }

        if (root.contains("formulas")) {
            if (!parse_formulas(root["formulas"], formulas_, error)) return false;
        }

        if (root.contains("console")) {
            if (!parse_console(root["console"], console_, error)) return false;
            has_console_ = true;
        }

        if (root.contains("api")) {
            if (!parse_api(root["api"], api_, error)) return false;
            has_api_ = true;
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
        if (port.poll_interval_ms <= 0) {
            error = "端口 " + port.port_label + ": poll_interval_ms 必须大于 0";
            return false;
        }

        for (const auto& ch : port.channels) {
            const std::string cwhere =
                "端口 " + port.port_label + " 通道 " + std::to_string(ch.id);
            if (ch.slave_id < 0) {
                error = cwhere + ": 缺少 slave_id";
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
                    if (reg.has_limit && reg.limit.min_limit > reg.limit.max_limit) {
                        error = rwhere + ": limit 上下限颠倒";
                        return false;
                    }
                    if (reg.alarm.enable) {
                        if (reg.type != RegValueType::Int16 &&
                            reg.type != RegValueType::Uint16) {
                            error = rwhere + ": alarm 仅支持 int16/uint16";
                            return false;
                        }
                        if (reg.alarm.bit < 0 || reg.alarm.bit >= 16) {
                            error = rwhere + ": alarm.bit 越界（0~15）";
                            return false;
                        }
                        if (reg.alarm.edge != "high" && reg.alarm.edge != "low" &&
                            reg.alarm.edge != "both") {
                            error = rwhere + ": alarm.edge 须为 high/low/both";
                            return false;
                        }
                        if (!reg.bits.empty()) {
                            bool found = false;
                            for (const auto& b : reg.bits) {
                                if (b.bit == reg.alarm.bit) {
                                    found = true;
                                    break;
                                }
                            }
                            if (!found) {
                                error = rwhere +
                                        ": alarm.bit 不在 bits 列表中（位报警须指向 bits 中的一位）";
                                return false;
                            }
                        }
                        if (reg.has_limit) {
                            error = rwhere + ": alarm 与 limit 不能同时配置";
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
        if (control_.slave_id < 0) {
            error = "control: 缺少 slave_id";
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

    if (has_console_) {
        if (console_.port < 1 || console_.port > 65535) {
            error = "console: port 超出 1~65535 范围";
            return false;
        }
    }

    if (has_api_) {
        if (api_.port < 1 || api_.port > 65535) {
            error = "api: port 超出 1~65535 范围";
            return false;
        }
        if (api_.stream_interval_ms < 200) {
            error = "api: stream_interval_ms 不能小于 200";
            return false;
        }
        if (api_.max_clients < 1 || api_.max_clients > 64) {
            error = "api: max_clients 超出 1~64 范围";
            return false;
        }
    }

    std::set<int> linkage_do_nos;
    for (const auto& rule : linkages_) {
        if (!rule.enable) continue;
        const std::string rwhere = "linkage 规则 '" + display_name(rule) + "'";
        if (!has_control_) {
            error = rwhere + ": 配置了联动但没有 control 段";
            return false;
        }
        if (rule.channel.empty()) {
            error = rwhere + ": 缺少 'channel'";
            return false;
        }
        if (rule.reg.empty()) {
            error = rwhere + ": 缺少 'reg'";
            return false;
        }
        if (rule.do_no < 0 || rule.do_no > 7) {
            error = rwhere + ": do_no 超出 0~7 范围";
            return false;
        }
        bool do_defined = false;
        for (const auto& d : control_.do_channels) {
            if (d.do_no == rule.do_no) {
                do_defined = true;
                break;
            }
        }
        if (!do_defined) {
            error = rwhere + ": do_no " + std::to_string(rule.do_no) +
                    " 未在 control.do_channels 中定义";
            return false;
        }
        if (!linkage_do_nos.insert(rule.do_no).second) {
            std::cerr << "警告: " << rwhere << ": DO" << rule.do_no
                      << " 被多条联动规则使用，动作会相互覆盖\n";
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
    if (has_console_) {
        std::cout << "Console 0.0.0.0:" << console_.port
                  << "（单客户端，无密码）" << std::endl;
    }
    if (has_api_) {
        std::cout << "Api 0.0.0.0:" << api_.port
                  << "（SSE/HTTP" << (api_.token.empty() ? "，无认证" : "，token 认证")
                  << "）" << std::endl;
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
