#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "tag/ModbusConfig.h"
#include "tag/TagDef.h"

// 配置编译结果：全局点表 + 按通道（channel id）索引的点位 id
struct CompiledTags {
    TagTable table;
    std::map<int, std::vector<uint32_t>> by_channel;
};

/**
 * @brief 把静态配置编译成运行期点表。
 *
 * 无 bits 的寄存器生成一条整寄存器 TagDef；bits 非空则每个位一条。
 * tag.id 按编译顺序连续分配，作为 PointValue 数组下标。
 *
 * @param[in]  cfg   已解析并完成继承的配置。
 * @param[out] out   编译结果（点表 + by_channel 索引）。
 * @param[out] error 失败原因；全表无点位时报错。
 * @return 成功返回 true。
 */
bool compile_tags(const ModbusConfig& cfg, CompiledTags& out, std::string& error);

/**
 * @brief 查找点位所属的 BlockConfig。
 *
 * 按 TagDef::channel_id 定位通道后，用 TagDef::reg 指针在块的寄存器中匹配；
 * 依赖 tag.reg 指向 cfg 内的寄存器（即 compile_tags 的产物）。
 *
 * @param[in] cfg 点位所在的配置。
 * @param[in] tag 编译点表条目。
 * @return 命中返回块指针；未找到返回 nullptr。
 */
const BlockConfig* find_block(const ModbusConfig& cfg, const TagDef& tag);

/**
 * @brief 查找点位所属的 PortConfig。
 *
 * 通道 id 全局唯一（validate 校验），直接遍历端口按 id 匹配所在端口。
 *
 * @param[in] cfg 点位所在的配置。
 * @param[in] tag 编译点表条目。
 * @return 命中返回端口指针；未找到返回 nullptr。
 */
const PortConfig* find_port(const ModbusConfig& cfg, const TagDef& tag);
