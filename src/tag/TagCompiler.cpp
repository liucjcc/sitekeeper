#include "tag/TagCompiler.h"

bool compile_tags(const ModbusConfig& cfg, CompiledTags& out, std::string& error) {
    error.clear();
    out = CompiledTags();

    for (const auto& port : cfg.ports()) {
        for (const auto& ch : port.channels) {
            for (const auto& blk : ch.blocks) {
                for (const auto& reg : blk.registers) {
                    const uint16_t addr =
                        static_cast<uint16_t>(blk.start_addr + reg.offset);

                    auto add_tag = [&](int8_t bit_index) {
                        TagDef tag;
                        tag.id = static_cast<uint32_t>(out.table.tags.size());
                        tag.reg = &reg;
                        tag.device_id = static_cast<uint16_t>(ch.id);
                        tag.reg_addr = addr;
                        tag.bit_index = bit_index;
                        out.table.tags.push_back(tag);
                        out.by_device[ch.id].push_back(tag.id);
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
    return true;
}
