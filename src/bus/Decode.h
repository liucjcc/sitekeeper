#pragma once

#include <cstdint>

#include "snap/PointValue.h"
#include "tag/ModbusConfig.h"

// 按字节序把两个 16 位寄存器合并为 32 位值
uint32_t combine32(uint16_t reg_hi, uint16_t reg_lo, ByteOrder32 order);

// 把一个寄存器窗口（reg.length 个 16 位字）解码为点位值。
// bit_index >= 0 时输出该位（0/1），否则输出数值本身。
// transform（公式/BCD）暂不求值：value = raw。
void decode_register(const RegisterConfig& reg, int bit_index,
                     const uint16_t* words, PointValue& out);
