#include "bus/Decode.h"

#include <cstring>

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

    switch (reg.type) {
    case RegValueType::Bool:
        out.value = words[0] ? 1.0 : 0.0;
        break;
    case RegValueType::Int16:
        out.value = static_cast<double>(static_cast<int16_t>(words[0]));
        break;
    case RegValueType::Uint16:
        out.value = static_cast<double>(words[0]);
        break;
    case RegValueType::Int32: {
        const uint32_t u = combine32(words[0], words[1], reg.byte_order);
        out.value = static_cast<double>(static_cast<int32_t>(u));
        break;
    }
    case RegValueType::Uint32:
        out.value = static_cast<double>(combine32(words[0], words[1], reg.byte_order));
        break;
    case RegValueType::Float: {
        const uint32_t u = combine32(words[0], words[1], reg.byte_order);
        float f = 0.0f;
        std::memcpy(&f, &u, sizeof(f));
        out.value = static_cast<double>(f);
        break;
    }
    case RegValueType::String:
        // 字符串点位暂不进入 PointValue，标记为 Bad
        out.quality = Quality::Bad;
        return;
    default:
        out.quality = Quality::Bad;
        return;
    }

    if (bit_index >= 0) {
        const uint32_t bits =
            (reg.length >= 2) ? combine32(words[0], words[1], reg.byte_order)
                              : static_cast<uint32_t>(words[0]);
        out.value = static_cast<double>((bits >> bit_index) & 1u);
    }

    out.raw = out.value;
}
