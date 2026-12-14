/**
 * @file GameIdParseUtils.h
 * @brief 零堆分配无符号 64 位标识符文本解析内部辅助工具
 */

#pragma once

#include "CoreMinimal.h"
#include "Containers/StringView.h"

namespace Game::Private {

/**
 * @brief 将单个十六进制字符校验并转换至 [0, 15]
 * @param Ch 输入字符
 * @param OutDigit 传出十六进制数值
 * @return 为合法十六进制字符返回 true
 */
[[nodiscard]] inline bool TryParseHexDigit(TCHAR Ch, uint64& OutDigit) noexcept {
    if (Ch >= TEXT('0') && Ch <= TEXT('9')) {
        OutDigit = static_cast<uint64>(Ch - TEXT('0'));
        return true;
    }
    if (Ch >= TEXT('a') && Ch <= TEXT('f')) {
        OutDigit = 10ULL + static_cast<uint64>(Ch - TEXT('a'));
        return true;
    }
    if (Ch >= TEXT('A') && Ch <= TEXT('F')) {
        OutDigit = 10ULL + static_cast<uint64>(Ch - TEXT('A'));
        return true;
    }
    return false;
}

/**
 * @brief 零堆分配高性能解析十进制或 0x 前缀十六进制无符号 64 位整数
 * @param InView 输入字符串切片
 * @param OutValue 传出解析结果
 * @return 解析成功且无溢出返回 true，存在非法字符或溢出返回 false
 */
[[nodiscard]] inline bool ParseUInt64FromView(FStringView InView, uint64& OutValue) noexcept {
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
            if (!TryParseHexDigit(Ch, Digit) || Result > (MAX_uint64 >> 4)) {
                return false;
            }
            Result = (Result << 4) | Digit;
        }
    } else {
        for (const TCHAR Ch : InView) {
            if (Ch < TEXT('0') || Ch > TEXT('9')) {
                return false;
            }
            const uint64 Digit = static_cast<uint64>(Ch - TEXT('0'));
            if (Result > (MAX_uint64 - Digit) / 10ULL) {
                return false;
            }
            Result = Result * 10ULL + Digit;
        }
    }
    OutValue = Result;
    return true;
}

}  // namespace Game::Private
