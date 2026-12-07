#pragma once

struct CompiledTags;
class SnapshotStore;

/**
 * @brief 按当前快照计算全部边缘计算点位，结果写回快照。
 *
 * 输入点位全部为 Good 且表达式求值成功时输出 Good；否则输出 Bad 且值置 0。
 * 无计算点位时不做任何事。应在每轮采集写入快照后调用。
 *
 * @param[in]     tags 编译点表（含计算点位定义与输入 id）。
 * @param[in,out] snap 全局最新值快照。
 */
void evaluate_computed(const CompiledTags& tags, SnapshotStore& snap);
