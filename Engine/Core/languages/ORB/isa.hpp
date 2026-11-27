
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace Prime::ORB {

// Immediate type tags. The numeric values ARE the tag bytes in the binary.
enum class T : uint8_t { I8, I16, I32, I64, U8, U16, U32, U64, F16, F32, F64 };

constexpr uint8_t  TAG_REG     = 0xFF;   // operand marker: register, followed by u64 index
constexpr uint64_t DATA_BASE   = 0x1000; // VM address of the data section (0..0xFFF = null guard)
constexpr size_t   HEADER_SIZE = 15;     // "ORB" + main(u32) + relocCount(u32) + dataOffset(u32)

enum Op : uint8_t {
    MOVE = 0x00, RET = 0x01, ADD = 0x02, SUB = 0x03, MUL = 0x04, DIV = 0x05, CALL = 0x06,
    BLOCK_OPEN = 0x07, JMP = 0x08, CMP = 0x09, JMP_EQ = 0x0A, JMP_NE = 0x0B, JMP_GT = 0x0C,
    JMP_LT = 0x0D, BLOCK_CLOSE = 0x0F, STORE = 0x10, POP = 0x1D, PUSH = 0x1E, LOAD = 0x20,
    SYSCALL = 0x30,
    MOD = 0x80, AND = 0x81, OR = 0x82, XOR = 0x83, NOT = 0x84, SHL = 0x85, SHR = 0x86,
    SAR = 0x87, NEG = 0x88
};

inline bool isFloat(T t)  { return t >= T::F16; }
inline bool isSigned(T t) { return t <= T::I64; }
inline int widthOf(T t) {
    switch (t) {
        case T::I8:  case T::U8:                return 1;
        case T::I16: case T::U16: case T::F16:  return 2;
        case T::I32: case T::U32: case T::F32:  return 4;
        default:                                return 8;
    }
}

// IEEE half <-> float (needed for the f16 immediate type).
inline float halfToFloat(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1F, m = h & 0x3FF;
    float r;
    if (e == 0)       r = std::ldexp((float)m, -24);
    else if (e == 31) r = m ? NAN : INFINITY;
    else              r = std::ldexp((float)(m | 0x400), (int)e - 25);
    return s ? -r : r;
}

inline uint16_t floatToHalf(float f) {
    uint32_t x; std::memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000;
    uint32_t mant = x & 0x7FFFFF;
    if (((x >> 23) & 0xFF) == 0xFF) return (uint16_t)(sign | 0x7C00 | (mant ? 0x200 : 0)); // inf / nan
    int32_t exp = (int32_t)((x >> 23) & 0xFF) - 127 + 15;
    if (exp >= 31) return (uint16_t)(sign | 0x7C00);          // overflow -> inf
    if (exp <= 0) {                                           // subnormal or zero
        if (exp < -10) return (uint16_t)sign;
        mant |= 0x800000;
        int shift = 14 - exp;
        uint32_t half = mant >> shift;
        uint32_t rem = mant & ((1u << shift) - 1), mid = 1u << (shift - 1);
        if (rem > mid || (rem == mid && (half & 1))) ++half;
        return (uint16_t)(sign | half);
    }
    uint32_t half = ((uint32_t)exp << 10) | (mant >> 13);
    uint32_t rem = mant & 0x1FFF;
    if (rem > 0x1000 || (rem == 0x1000 && (half & 1))) ++half; // carry into exponent is correct
    return (uint16_t)(sign | half);
}

} // namespace orb