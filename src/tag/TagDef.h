#pragma once

#include <cstdint>
#include <vector>

// RegisterConfig 定义在采集配置层（ModbusConfig）。
struct RegisterConfig;

// 运行期点表条目：由静态配置（ChannelConfig / BlockConfig / RegisterConfig）
struct TagDef {
    uint32_t              id = 0;            // 运行索引，= PointValue 数组下标
    const RegisterConfig* reg = nullptr;     // 原始配置（transform / bits / unit 等）
    uint16_t              channel_id = 0;    // 所属 ChannelConfig::id
    uint16_t              reg_addr = 0;      // 绝对寄存器地址 = block.start_addr + reg.offset
    int8_t                bit_index = -1;    // -1 = 整寄存器；>=0 = 取该寄存器的第 N 位
};

// 编译后的完整点表：下标即 TagDef::id
struct TagTable {
    std::vector<TagDef> tags;

    /**
     * @brief 按 id 查找点位。
     * @param[in] id 点位 id。
     * @return 命中返回指针；越界返回 nullptr。
     */
    const TagDef* find(uint32_t id) const {
        return id < tags.size() ? &tags[id] : nullptr;
    }
};
