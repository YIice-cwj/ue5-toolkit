/**
 * @file GameHashUtils.h
 * @brief 底层零分配雪崩散列与无符号 64 位整数字符串解析工具
 */

#pragma once

#include "CoreMinimal.h"
#include "Containers/StringView.h"

namespace Game::Hash {

/**
 * @brief 64 位整数极致雪崩散列算法（MurmurHash3 64-bit Finalizer，单周期无分支位运算）
 * @param Value 待散列 64 位数值
 * @return 散列均匀的 32 位哈希码
 */
[[nodiscard]] inline constexpr uint32 Hash64To32(uint64 Value) noexcept {
    Value ^= Value >> 33;
    Value *= 0xff51afd7ed558ccdULL;
    Value ^= Value >> 33;
    Value *= 0xc4ceb9fe1a85ec53ULL;
    Value ^= Value >> 33;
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
 * @brief 编译期 FNV-1a 64 位字节串哈希计算器（零运行时开销与零跨线程静态初始化锁）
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
    Hash ^= Hash >> 33;
    Hash *= 0xff51afd7ed558ccdULL;
    Hash ^= Hash >> 33;
    Hash *= 0xc4ceb9fe1a85ec53ULL;
    Hash ^= Hash >> 33;
    return Hash;
}

}  // namespace Game::Hash

namespace Game::Private {

/**
 * @brief 零堆分配高性能解析十进制或 0x 前缀十六进制无符号 64 位整数
 * @param InView 输入字符串切片
 * @param OutValue 传出解析结果
 * @return 解析成功且无溢出返回 true，存在非法字符或溢出返回 false
 */
inline bool ParseUInt64FromView(FStringView InView, uint64& OutValue) noexcept {
    InView = InView.TrimStartAndEnd();
    if (InView.IsEmpty()) {
        return false;
    }
    bool bHex = false;
    if (InView.StartsWith(TEXT("0x"), ESearchCase::IgnoreCase)) {
        bHex = true;
        InView.RemovePrefix(2);
        if (InView.IsEmpty()) {
            return false;
        }
    }
    uint64 Result = 0;
    if (bHex) {
        for (const TCHAR Ch : InView) {
            uint64 Digit = 0;
            if (Ch >= TEXT('0') && Ch <= TEXT('9')) {
                Digit = Ch - TEXT('0');
            } else if (Ch >= TEXT('a') && Ch <= TEXT('f')) {
                Digit = 10 + (Ch - TEXT('a'));
            } else if (Ch >= TEXT('A') && Ch <= TEXT('F')) {
                Digit = 10 + (Ch - TEXT('A'));
            } else {
                return false;
            }
            if (Result > (0xFFFFFFFFFFFFFFFFULL >> 4)) {
                return false;
            }
            Result = (Result << 4) | Digit;
        }
    } else {
        for (const TCHAR Ch : InView) {
            if (Ch < TEXT('0') || Ch > TEXT('9')) {
                return false;
            }
            const uint64 Digit = Ch - TEXT('0');
            if (Result > (0xFFFFFFFFFFFFFFFFULL - Digit) / 10ULL) {
                return false;
            }
            Result = Result * 10ULL + Digit;
        }
    }
    OutValue = Result;
    return true;
}

}  // namespace Game::Private
