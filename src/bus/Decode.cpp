#include "bus/Decode.h"

#include <cmath>
#include <cstring>

#include "bus/Formula.h"

namespace {

// BCD：低半字节为最低位十进制数，任一半字节 > 9 视为非法
bool decode_bcd(uint32_t raw, int digits, double& value) {
    uint32_t result = 0;
    uint32_t base = 1;
    for (int i = 0; i < digits; ++i) {
        const uint32_t digit = raw & 0x0Fu;
        if (digit > 9) return false;
        result += digit * base;
        raw >>= 4;
        base *= 10;
    }
    value = static_cast<double>(result);
    return true;
}

} // namespace

uint32_t combine32(uint16_t reg_hi, uint16_t reg_lo, ByteOrder32 order) {
    const uint32_t raw =
        (static_cast<uint32_t>(reg_hi) << 16) | static_cast<uint32_t>(reg_lo);

    switch (order) {
    case ByteOrder32::BADC:
        return ((raw & 0xFF00FF00u) >> 8) | ((raw & 0x00FF00FFu) << 8);
    case ByteOrder32::CDAB:
        return (raw >> 16) | (raw << 16);
    case ByteOrder32::DCBA:
        return (raw >> 24) | ((raw >> 8) & 0x0000FF00u) |
               ((raw << 8) & 0x00FF0000u) | (raw << 24);
    default: // None / ABCD
        return raw;
    }
}

void decode_register(const RegisterConfig& reg, int bit_index,
                     const uint16_t* words, PointValue& out) {
    out.quality = Quality::Good;

    double numeric = 0.0;
    switch (reg.type) {
    case RegValueType::Bool:
        numeric = words[0] ? 1.0 : 0.0;
        break;
    case RegValueType::Int16:
        numeric = static_cast<double>(static_cast<int16_t>(words[0]));
        break;
    case RegValueType::Uint16:
        numeric = static_cast<double>(words[0]);
        break;
    case RegValueType::Int32: {
        const uint32_t u = combine32(words[0], words[1], reg.byte_order);
        numeric = static_cast<double>(static_cast<int32_t>(u));
        break;
    }
    case RegValueType::Uint32:
        numeric = static_cast<double>(combine32(words[0], words[1], reg.byte_order));
        break;
    case RegValueType::Float: {
        const uint32_t u = combine32(words[0], words[1], reg.byte_order);
        float f = 0.0f;
        std::memcpy(&f, &u, sizeof(f));
        if (!std::isfinite(f)) {
            // 非有限浮点（NaN/Inf）不可用，避免污染快照和上传
            out.raw = 0.0;
            out.value = 0.0;
            out.quality = Quality::Bad;
            return;
        }
        numeric = static_cast<double>(f);
        break;
    }
    default:
        out.quality = Quality::Bad;
        return;
    }

    out.raw = numeric;   // raw 始终保存寄存器原始值，transform 只影响 value

    if (bit_index >= 0) {
        const uint32_t bits =
            (reg.length >= 2) ? combine32(words[0], words[1], reg.byte_order)
                              : static_cast<uint32_t>(words[0]);
        out.value = static_cast<double>((bits >> bit_index) & 1u);
        return;
    }

    switch (reg.transform.type) {
    case TransformType::Formula:
        out.value = eval_formula(reg.transform.expression, numeric);
        if (!std::isfinite(out.value)) {
            // 变换结果非有限（除零/溢出等）不可用，避免污染快照和告警
            out.value = 0.0;
            out.quality = Quality::Bad;
        }
        break;
    case TransformType::BCD: {
        const uint32_t bits = (reg.length >= 2)
                                  ? combine32(words[0], words[1], reg.byte_order)
                                  : static_cast<uint32_t>(words[0]);
        double decoded = 0.0;
        if (!decode_bcd(bits, reg.transform.bcd_digits, decoded)) {
            out.value = 0.0;
            out.quality = Quality::Bad;
            return;
        }
        out.value = decoded;
        break;
    }
    default:
        out.value = numeric;
        break;
    }
}
