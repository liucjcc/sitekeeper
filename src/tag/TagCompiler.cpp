#include "tag/TagCompiler.h"

#include <set>
#include <utility>

namespace {

// 与 console / 快照显示一致的点位全名：整寄存器 reg.name；位点位 reg.name.bit.name
std::string tag_full_name(const TagDef& tag) {
    const RegisterConfig& reg = *tag.reg;
    if (tag.bit_index >= 0) {
        for (const auto& bit : reg.bits) {
            if (bit.bit == tag.bit_index && !bit.name.empty()) {
                return reg.name + "." + bit.name;
            }
        }
        return reg.name + "#" + std::to_string(static_cast<int>(tag.bit_index));
    }
    return reg.name;
}

} // namespace

bool compile_tags(const ModbusConfig& cfg, CompiledTags& out, std::string& error) {
    error.clear();
    out = CompiledTags();

    std::set<std::string> point_names;   // 全局点位全名唯一（含位点位）

    for (const auto& port : cfg.ports()) {
        if (!port.enable) continue;
        for (const auto& ch : port.channels) {
            for (const auto& blk : ch.blocks) {
                for (const auto& reg : blk.registers) {
                    const std::string rwhere =
                        "端口 " + port.port_label + " 通道 " + std::to_string(ch.id) +
                        " 寄存器 '" + reg.name + "'";

                    if (reg.name.empty()) {
                        error = "端口 " + port.port_label + " 通道 " +
                                std::to_string(ch.id) + ": offset=" +
                                std::to_string(reg.offset) + " 的寄存器缺少 name";
                        return false;
                    }

                    std::set<int> bit_nums;
                    std::set<std::string> bit_names;
                    for (const auto& bit : reg.bits) {
                        if (!bit_nums.insert(static_cast<int>(bit.bit)).second) {
                            error = rwhere + ": bit " + std::to_string(bit.bit) +
                                    " 重复定义";
                            return false;
                        }
                        if (!bit.name.empty() &&
                            !bit_names.insert(bit.name).second) {
                            error = rwhere + ": bit 名称重复 '" + bit.name + "'";
                            return false;
                        }
                    }

                    const int reg_addr = blk.start_addr + reg.offset;
                    if (reg_addr > 0xFFFF) {
                        error = rwhere + ": 寄存器地址超过 65535";
                        return false;
                    }
                    const uint16_t addr = static_cast<uint16_t>(reg_addr);

                    auto add_tag = [&](int8_t bit_index) -> bool {
                        TagDef tag;
                        tag.id = static_cast<uint32_t>(out.table.tags.size());
                        tag.reg = &reg;
                        tag.channel_id = static_cast<uint16_t>(ch.id);
                        tag.reg_addr = addr;
                        tag.bit_index = bit_index;
                        const std::string full = tag_full_name(tag);
                        if (!point_names.insert(full).second) {
                            error = "点位名称重复: '" + full + "'（" + rwhere + "）";
                            return false;
                        }
                        out.table.tags.push_back(tag);
                        out.by_channel[ch.id].push_back(tag.id);
                        return true;
                    };

                    if (reg.bits.empty()) {
                        if (!add_tag(-1)) return false;
                    } else {
                        for (const auto& bit : reg.bits) {
                            if (!add_tag(static_cast<int8_t>(bit.bit))) return false;
                        }
                    }
                }
            }
        }
    }

    if (out.table.tags.empty()) {
        error = "配置中没有任何点位";
        return false;
    }

    std::map<std::string, uint32_t> name_to_id;
    for (const auto& tag : out.table.tags) {
        name_to_id.emplace(tag_full_name(tag), tag.id);
    }

    for (const auto& formula : cfg.formulas()) {
        if (name_to_id.count(formula.name) != 0) {
            error = "公式 " + formula.name + " 与现有点位重名";
            return false;
        }
        ComputedTagDef def;
        def.formula = &formula;
        def.id = static_cast<uint32_t>(out.total_points());
        def.input_ids.reserve(formula.inputs.size());
        for (const auto& input : formula.inputs) {
            const auto it = name_to_id.find(input.second);
            if (it == name_to_id.end()) {
                error = "公式 " + formula.name + " 的输入点位不存在: " + input.second;
                return false;
            }
            if (it->second >= out.table.tags.size()) {
                // 首版决策：不支持公式间级联（级联值会晚一帧，且增加依赖环风险）
                error = "公式 " + formula.name + " 的输入不支持引用计算点: " + input.second;
                return false;
            }
            def.input_ids.push_back(it->second);
        }
        name_to_id.emplace(formula.name, def.id);
        out.computed.push_back(def);
    }
    out.name_to_id = std::move(name_to_id);
    return true;
}

std::string point_name(const CompiledTags& compiled, uint32_t id) {
    const TagDef* tag = compiled.table.find(id);
    if (tag != nullptr) return tag_full_name(*tag);
    for (const auto& def : compiled.computed) {
        if (def.id == id) return def.formula->name;
    }
    return "tag" + std::to_string(id);
}

std::string point_label(const CompiledTags& compiled, uint32_t id) {
    const TagDef* tag = compiled.table.find(id);
    if (tag != nullptr) {
        const RegisterConfig& reg = *tag->reg;
        if (tag->bit_index >= 0) {
            for (const auto& bit : reg.bits) {
                if (bit.bit == tag->bit_index) {
                    return display_name(reg) + "." + display_name(bit);
                }
            }
            return display_name(reg) + "#" +
                   std::to_string(static_cast<int>(tag->bit_index));
        }
        return display_name(reg);
    }
    for (const auto& def : compiled.computed) {
        if (def.id == id) return display_name(*def.formula);
    }
    return "tag" + std::to_string(id);
}

const BlockConfig* find_block(const ModbusConfig& cfg, const TagDef& tag) {
    const ChannelConfig* ch = cfg.find_channel(tag.channel_id);
    if (ch == nullptr) return nullptr;
    for (const auto& blk : ch->blocks) {
        for (const auto& reg : blk.registers) {
            if (&reg == tag.reg) return &blk;
        }
    }
    return nullptr;
}

const PortConfig* find_port(const ModbusConfig& cfg, const TagDef& tag) {
    for (const auto& port : cfg.ports()) {
        for (const auto& c : port.channels) {
            if (c.id == tag.channel_id) return &port;
        }
    }
    return nullptr;
}
