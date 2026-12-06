#pragma once

#include <cstdint>

#include "snap/PointValue.h"
#include "tag/ModbusConfig.h"

/**
 * @brief 按字节序把两个 16 位寄存器字合并为 32 位值。
 * @param[in] reg_hi 第一个字（低地址）。
 * @param[in] reg_lo 第二个字（高地址）。
 * @param[in] order  字节序；None 与 ABCD 等价。
 * @return 合并后的 32 位值。
 */
uint32_t combine32(uint16_t reg_hi, uint16_t reg_lo, ByteOrder32 order);

/**
 * @brief 把一个寄存器窗口（reg.length 个 16 位字）解码为点位值。
 *
 * bit_index >= 0 时输出对应位（0/1），否则输出数值本身并应用 transform；
 * raw 始终保存寄存器原始值。未知类型、非有限浮点、非法 BCD
 * （半字节 > 9）标记为 Bad。
 *
 * @param[in]  reg       寄存器配置。
 * @param[in]  bit_index 位下标；-1 表示整寄存器。
 * @param[in]  words     寄存器窗口首地址，长度须 >= reg.length。
 * @param[out] out       解码结果（value/raw/quality）。
 */
void decode_register(const RegisterConfig& reg, int bit_index,
                     const uint16_t* words, PointValue& out);
