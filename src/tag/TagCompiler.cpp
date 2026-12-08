#include "tag/TagCompiler.h"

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

    for (const auto& port : cfg.ports()) {
        if (!port.enable) continue;
        for (const auto& ch : port.channels) {
            for (const auto& blk : ch.blocks) {
                for (const auto& reg : blk.registers) {
                    const uint16_t addr =
                        static_cast<uint16_t>(blk.start_addr + reg.offset);

                    auto add_tag = [&](int8_t bit_index) {
                        TagDef tag;
                        tag.id = static_cast<uint32_t>(out.table.tags.size());
                        tag.reg = &reg;
                        tag.channel_id = static_cast<uint16_t>(ch.id);
                        tag.reg_addr = addr;
                        tag.bit_index = bit_index;
                        out.table.tags.push_back(tag);
                        out.by_channel[ch.id].push_back(tag.id);
                    };

                    if (reg.bits.empty()) {
                        add_tag(-1);
                    } else {
                        for (const auto& bit : reg.bits) {
                            add_tag(static_cast<int8_t>(bit.bit));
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
