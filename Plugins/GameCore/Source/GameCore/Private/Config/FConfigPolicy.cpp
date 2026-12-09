/**
 * @file FConfigPolicy.cpp
 * @brief 配置策略规则管理实现（只读键前缀不区分大小写校验与发布期保护）
 */

#include "Config/FConfigPolicy.h"

#include "Config/GameCompileSwitches.h"
#include "Misc/StringBuilder.h"
#include "String/Find.h"

/**
 * @brief 判定指定键名在当前编译开关与运行时环境下是否属于固有只读键（大小写不敏感匹配）
 * @param Name 配置键名
 * @return 固有只读返回 true
 */
bool FConfigPolicy::IsBuiltinReadOnlyKey(FName Name) noexcept {
    TStringBuilder<128> KeyBuilder;
    Name.AppendString(KeyBuilder);
    const FStringView KeyText = KeyBuilder.ToView();
    if (UE::String::FindFirst(KeyText, TEXT("Env."), ESearchCase::IgnoreCase) == 0) {
        return true;
    }
    if constexpr (UE_BUILD_SHIPPING != 0) {
        if (UE::String::FindFirst(KeyText, TEXT("Dev."), ESearchCase::IgnoreCase) == 0) {
            return true;
        }
    }
    if constexpr (!Game::Config::bEnableGM) {
        if (KeyText.Equals(TEXT("Feature.GM"), ESearchCase::IgnoreCase)) {
            return true;
        }
    }
    return false;
}
