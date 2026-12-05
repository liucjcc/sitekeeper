#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "tag/ModbusConfig.h"
#include "tag/TagDef.h"

// 配置编译结果：全局点表 + 按设备（channel id）索引的点位 id
struct CompiledTags {
    TagTable table;
    std::map<int, std::vector<uint32_t>> by_device;
};

// ModbusConfig（静态层） -> TagTable（运行期只读点表）
// bits 非空的寄存器会展开成多条 TagDef（每条带 bit_index）。
bool compile_tags(const ModbusConfig& cfg, CompiledTags& out, std::string& error);
