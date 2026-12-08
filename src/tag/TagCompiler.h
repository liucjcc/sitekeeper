#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "tag/ModbusConfig.h"
#include "tag/TagDef.h"

// 边缘计算点位：id 接在采集点位之后（= 快照数组下标），输入点位已解析成 id
struct ComputedTagDef {
    uint32_t             id = 0;
    const FormulaConfig* formula = nullptr;
    std::vector<uint32_t> input_ids;   // 与 formula->inputs 同序
};

// 配置编译结果：全局点表 + 按通道（channel id）索引的点位 id + 计算点位
struct CompiledTags {
    TagTable table;
    std::map<int, std::vector<uint32_t>> by_channel;
    std::vector<ComputedTagDef> computed;   // id 顺延在 table.tags 之后
    std::map<std::string, uint32_t> name_to_id;   // 点位全名 → id（采集点 + 计算点）

    /**
     * @brief 采集点位 + 计算点位的总数（快照数组长度）。
     */
    std::size_t total_points() const { return table.tags.size() + computed.size(); }
};

/**
 * @brief 把静态配置编译成运行期点表。
 *
 * 无 bits 的寄存器生成一条整寄存器 TagDef；bits 非空则每个位一条。
 * tag.id 按编译顺序连续分配，作为 PointValue 数组下标。
 * 随后解析 formulas：输入点位名按 "reg.name" 或 "reg.name.bit.name" 查表，
 * 计算点位 id 顺延在采集点位之后。
 *
 * @param[in]  cfg   已解析并完成继承的配置。
 * @param[out] out   编译结果（点表 + by_channel 索引 + 计算点位）。
 * @param[out] error 失败原因；全表无点位、输入点位不存在或输出重名时报错。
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

/**
 * @brief 点位英文全名（与 snap/console 一致）。
 *
 * 整寄存器 reg.name，位点位 reg.name.bit_name（未定义位名时 reg.name#N），
 * 计算点为公式名；未知 id 回退 "tagN"。
 *
 * @param[in] compiled 编译点表。
 * @param[in] id       点位 id（采集点或计算点）。
 * @return 点位英文名。
 */
std::string point_name(const CompiledTags& compiled, uint32_t id);

/**
 * @brief 点位中文显示名（label 优先）。
 *
 * 整寄存器取寄存器 label，位点位 "寄存器显示名.位显示名"，计算点取公式 label；
 * 未知 id 回退 "tagN"。
 *
 * @param[in] compiled 编译点表。
 * @param[in] id       点位 id（采集点或计算点）。
 * @return 点位显示名。
 */
std::string point_label(const CompiledTags& compiled, uint32_t id);
