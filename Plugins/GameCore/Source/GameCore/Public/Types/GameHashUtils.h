/**
 * @file GameHashUtils.h
 * @brief 底层零分配雪崩散列工具
 */

#pragma once

#include "CoreMinimal.h"

namespace Game::Hash {

/**
 * @brief 64 位 MurmurHash3 fmix64 位混合终结器
 * @param Value 待混合 64 位整数
 * @return 均匀雪崩散列后的 64 位整数
 */
[[nodiscard]] inline constexpr uint64 Finalize64(uint64 Value) noexcept {
    Value ^= Value >> 33;
    Value *= 0xff51afd7ed558ccdULL;
    Value ^= Value >> 33;
    Value *= 0xc4ceb9fe1a85ec53ULL;
    Value ^= Value >> 33;
    return Value;
}

/**
 * @brief 64 位整数雪崩散列算法（MurmurHash3 64-bit Finalizer，确定性位混合运算）
 * @param Value 待散列 64 位数值
 * @return 散列均匀的 32 位哈希码
 */
[[nodiscard]] inline constexpr uint32 Hash64To32(uint64 Value) noexcept {
    Value = Finalize64(Value);
    return static_cast<uint32>(Value ^ (Value >> 32));
}

/**
 * @brief 编译期计算 ANSI 空结尾字符串长度
 * @param Str 字节串首指针
 * @return 字符串长度（不含结尾空字符）
 */
[[nodiscard]] inline constexpr size_t StrLenAnsi(const char* Str) noexcept {
    size_t Len = 0;
    while (Str[Len] != '\0') {
        ++Len;
    }
    return Len;
}

/**
 * @brief FNV-1a 64 + MurmurHash3 fmix64 混合字节串哈希计算器（支持编译期与运行期求值）
 * @param Data 字节串首指针
 * @param Length 字节长度（不含结尾空字符）
 * @return 64 位稳定哈希值
 */
[[nodiscard]] inline constexpr uint64 HashAnsi64(const char* Data, size_t Length) noexcept {
    uint64 Hash = 14695981039346656037ULL;
    for (size_t Index = 0; Index < Length; ++Index) {
        Hash ^= static_cast<uint8>(Data[Index]);
        Hash *= 1099511628211ULL;
    }
    return Finalize64(Hash);
}

}  // namespace Game::Hash
