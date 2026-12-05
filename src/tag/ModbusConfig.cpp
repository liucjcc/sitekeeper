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
    else if (s == "string") t = RegValueType::String;
    else return false;
    return true;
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

bool string_byte_order_from_string(const std::string& s, StringByteOrder& sbo) {
    if (s == "HighLow") { sbo = StringByteOrder::HighLow; return true; }
    if (s == "LowHigh") { sbo = StringByteOrder::LowHigh; return true; }
    return false;
}

bool transform_type_from_string(const std::string& s, TransformType& t) {
    if (s == "none")    t = TransformType::None;
    else if (s == "formula") t = TransformType::Formula;
    else if (s == "bcd")     t = TransformType::Bcd;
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
    reg.length = jr.value("length", 1);
    reg.name = jr.value("name", std::string());
    reg.decimals = jr.value("decimals", 0);
    reg.unit = jr.value("unit", std::string());

    const std::string type = jr.value("type", std::string());
    if (!reg_type_from_string(type, reg.type)) {
        error = where + ": 未知类型 '" + type + "'";
        return false;
    }

    const std::string bo = jr.value("byte_order", std::string("none"));
    if (!byte_order_from_string(bo, presets, reg.byte_order)) {
        error = where + ": 未知 byte_order '" + bo + "'";
        return false;
    }

    const std::string sbo = jr.value("string_byte_order", std::string("HighLow"));
    if (!string_byte_order_from_string(sbo, reg.string_byte_order)) {
        error = where + ": 未知 string_byte_order '" + sbo + "'";
        return false;
    }

    if (jr.contains("limit")) {
        const auto& jl = jr["limit"];
        reg.has_limit = true;
        reg.limit.min_limit = jl.value("min_limit", 0.0);
        reg.limit.max_limit = jl.value("max_limit", 0.0);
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
    if (!jc.contains("id") || !jc["id"].is_number_integer()) {
        error = where + ": channel 缺少必填字段 'id'";
        return false;
    }
    ch.id = jc["id"].get<int>();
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
    port.serial_port = jp.value("serial_port", std::string());
    port.serial_settings = jp.value("serial_settings", std::string());
    port.slave_id = jp.value("slave_id", -1);
    port.poll_interval_ms = jp.value("poll_interval_ms", 1000);
    port.states_register = static_cast<int16_t>(jp.value("states_register", 0));

    if (jp.contains("gps_config")) {
        const auto& jg = jp["gps_config"];
        port.gps.lon_addr = static_cast<int16_t>(jg.value("lon_addr", -1));
        port.gps.lat_addr = static_cast<int16_t>(jg.value("lat_addr", -1));
        port.gps.utc_addr = static_cast<int16_t>(jg.value("utc_addr", -1));
        port.gps.valid_addr = static_cast<int16_t>(jg.value("valid_addr", -1));
    }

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
    out.port_label = jc.value("port_label", std::string());
    out.serial_port = jc.value("serial_port", std::string());
    out.serial_settings = jc.value("serial_settings", std::string());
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
            DoChannelConfig dc;
            dc.do_no = static_cast<uint8_t>(jd["do_no"].get<int>());
            dc.name = jd.value("name", std::string());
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
            DiChannelConfig dc;
            dc.di_no = static_cast<uint8_t>(jd["di_no"].get<int>());
            dc.name = jd.value("name", std::string());
            out.di_channels.push_back(dc);
            ++idx;
        }
    }
    return true;
}

} // namespace

bool ModbusConfig::load_config(const std::string& filepath, std::string& error) {
    error.clear();
    ports_.clear();
    byte_order_presets_.clear();
    control_ = ControlConfig();
    has_control_ = false;
    string_byte_order_ = StringByteOrder::HighLow;

    json root;
    if (!read_json_file(filepath, root, error)) return false;

    try {
        if (!root.is_object()) {
            error = "配置根节点必须是对象";
            return false;
        }

        const std::string sbo = root.value("string_byte_order", std::string("HighLow"));
        if (!string_byte_order_from_string(sbo, string_byte_order_)) {
            error = "根节点: 未知 string_byte_order '" + sbo + "'";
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

        if (root.contains("control")) {
            if (!parse_control(root["control"], control_, error)) return false;
            has_control_ = true;
        }
    } catch (const std::exception& e) {
        error = std::string("配置字段类型错误: ") + e.what();
        return false;
    }

    resolve_inheritance();
    return validate(error);
}

void ModbusConfig::resolve_inheritance() {
    for (auto& port : ports_) {
        for (auto& ch : port.channels) {
            if (ch.slave_id < 0) ch.slave_id = port.slave_id;
        }
    }
}

bool ModbusConfig::validate(std::string& error) const {
    std::set<std::string> port_labels;
    std::set<int> channel_ids;

    for (const auto& port : ports_) {
        if (port.port_label.empty()) {
            error = "port_label 不能为空";
            return false;
        }
        if (!port_labels.insert(port.port_label).second) {
            error = "port_label 重复: " + port.port_label;
            return false;
        }
        if (port.serial_port.empty()) {
            error = "端口 " + port.port_label + ": serial_port 不能为空";
            return false;
        }
        if (port.slave_id < 0) {
            error = "端口 " + port.port_label + ": 缺少 slave_id";
            return false;
        }
        if (port.poll_interval_ms <= 0) {
            error = "端口 " + port.port_label + ": poll_interval_ms 必须大于 0";
            return false;
        }

        for (const auto& ch : port.channels) {
            const std::string cwhere =
                "端口 " + port.port_label + " 通道 " + std::to_string(ch.id);
            if (ch.id < 0) {
                error = "端口 " + port.port_label + ": 通道 id 不能为负";
                return false;
            }
            if (!channel_ids.insert(ch.id).second) {
                error = "通道 id 重复: " + std::to_string(ch.id);
                return false;
            }
            if (ch.slave_id < 0) {
                error = cwhere + ": slave_id 未能解析";
                return false;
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
                    if (reg.offset < 0 || reg.length <= 0) {
                        error = rwhere + ": offset/length 非法";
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

                    if (reg.type != RegValueType::String &&
                        reg.type != RegValueType::Float) {
                        continue; // 数值类型继续做宽度和位检查
                    }
                    if (reg.type == RegValueType::Float && reg.length != 2) {
                        error = rwhere + ": float 必须占 2 个寄存器";
                        return false;
                    }
                }
            }
        }
    }

    // 数值类型宽度与位定义检查单独一轮，便于读
    for (const auto& port : ports_) {
        for (const auto& ch : port.channels) {
            for (const auto& blk : ch.blocks) {
                for (const auto& reg : blk.registers) {
                    const std::string rwhere =
                        "端口 " + port.port_label + " 通道 " + std::to_string(ch.id) +
                        " 寄存器 '" + reg.name + "'";

                    int expect = 0;
                    switch (reg.type) {
                    case RegValueType::Bool:
                    case RegValueType::Int16:
                    case RegValueType::Uint16:
                        expect = 1;
                        break;
                    case RegValueType::Int32:
                    case RegValueType::Uint32:
                    case RegValueType::Float:
                        expect = 2;
                        break;
                    default:
                        expect = 0;
                        break;
                    }
                    if (expect > 0 && reg.length != expect) {
                        error = rwhere + ": length 与 type 不匹配";
                        return false;
                    }

                    if (!reg.bits.empty()) {
                        if (reg.type == RegValueType::Float ||
                            reg.type == RegValueType::String) {
                            error = rwhere + ": float/string 不支持 bits";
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
                    if (reg.transform.type == TransformType::Bcd) {
                        if (reg.type == RegValueType::Float ||
                            reg.type == RegValueType::String ||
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
                }
            }
        }
    }

    if (has_control_) {
        if (control_.port_label.empty()) {
            error = "control: port_label 不能为空";
            return false;
        }
        if (control_.serial_port.empty()) {
            error = "control: serial_port 不能为空";
            return false;
        }
        if (control_.slave_id < 0) {
            error = "control: 缺少 slave_id";
            return false;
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
        std::cout << "Port " << port.port_label << " (" << port.serial_port
                  << ", " << port.serial_settings << ", slave=" << port.slave_id
                  << ", poll=" << port.poll_interval_ms << "ms)" << std::endl;
        for (const auto& ch : port.channels) {
            std::cout << "  Channel " << ch.id << " " << ch.name << " ["
                      << ch.label << "] slave=" << ch.slave_id << std::endl;
            for (const auto& blk : ch.blocks) {
                std::cout << "    Block @" << blk.start_addr
                          << " len=" << blk.length;
                if (!blk.description.empty()) std::cout << " (" << blk.description << ")";
                std::cout << std::endl;
                for (const auto& reg : blk.registers) {
                    std::cout << "      +" << reg.offset << " " << reg.name
                              << " : " << value_type_to_string(reg.type);
                    if (!reg.bits.empty()) std::cout << " bits=" << reg.bits.size();
                    if (reg.transform.type == TransformType::Formula)
                        std::cout << " formula=" << reg.transform.expression;
                    if (reg.transform.type == TransformType::Bcd)
                        std::cout << " bcd=" << reg.transform.bcd_digits;
                    std::cout << std::endl;
                }
            }
        }
    }
    if (has_control_) {
        std::cout << "Control " << control_.port_label << " (" << control_.serial_port
                  << ", slave=" << control_.slave_id << ")" << std::endl;
        std::cout << "  DO: " << control_.do_channels.size()
                  << "  DI: " << control_.di_channels.size() << std::endl;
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
    case RegValueType::String: return "string";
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
