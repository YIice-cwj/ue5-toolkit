/**
 * @file FConfigVariant.h
 * @brief 配置类型擦除变体定义与强类型写入结果码（标量零堆分配，FString 按字符串成员常规分配）
 */

#pragma once

#include <type_traits>

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Misc/TVariant.h"

namespace Game::Config {

/**
 * @brief 配置类型擦除变体（支持常用标量、字符串、引擎数学类型与 GameplayTag）
 */
using FConfigVariant = TVariant<bool, int32, int64, float, double, FString, FName, FVector, FRotator, FGameplayTag>;

/**
 * @brief 编译期判定类型 T 是否属于 FConfigVariant 支持的受限类型集合
 * @tparam T 待检测类型
 */
template <typename T>
inline constexpr bool bIsSupportedConfigValue =
    std::is_same_v<T, bool>
    || std::is_same_v<T, int32>
    || std::is_same_v<T, int64>
    || std::is_same_v<T, float>
    || std::is_same_v<T, double>
    || std::is_same_v<T, FString>
    || std::is_same_v<T, FName>
    || std::is_same_v<T, FVector>
    || std::is_same_v<T, FRotator>
    || std::is_same_v<T, FGameplayTag>;

/**
 * @brief 获取变体当前承载的具体类型名静态字面量（零堆分配）
 * @param InVariant 源配置变体
 * @return 类型名字面量（如 TEXT("bool")、TEXT("int32")、TEXT("FString") 等）
 */
[[nodiscard]] inline const TCHAR* GetVariantTypeName(const FConfigVariant& InVariant) noexcept {
    const TCHAR* TypeName = TEXT("未知类型");
    Visit([&TypeName](const auto& Stored) {
        using FStoredType = std::decay_t<decltype(Stored)>;
        if constexpr (std::is_same_v<FStoredType, bool>) {
            TypeName = TEXT("bool");
        } else if constexpr (std::is_same_v<FStoredType, int32>) {
            TypeName = TEXT("int32");
        } else if constexpr (std::is_same_v<FStoredType, int64>) {
            TypeName = TEXT("int64");
        } else if constexpr (std::is_same_v<FStoredType, float>) {
            TypeName = TEXT("float");
        } else if constexpr (std::is_same_v<FStoredType, double>) {
            TypeName = TEXT("double");
        } else if constexpr (std::is_same_v<FStoredType, FString>) {
            TypeName = TEXT("FString");
        } else if constexpr (std::is_same_v<FStoredType, FName>) {
            TypeName = TEXT("FName");
        } else if constexpr (std::is_same_v<FStoredType, FVector>) {
            TypeName = TEXT("FVector");
        } else if constexpr (std::is_same_v<FStoredType, FRotator>) {
            TypeName = TEXT("FRotator");
        } else if constexpr (std::is_same_v<FStoredType, FGameplayTag>) {
            TypeName = TEXT("FGameplayTag");
        }
    }, InVariant);
    return TypeName;
}

}  // namespace Game::Config

/**
 * @brief SetConfig 配置写入结果码
 */
enum class ESetConfigResult : uint8 {
    /**
     * @brief 写入成功（包含首次注册与运行时覆盖）
     */
    Applied,

    /**
     * @brief 写入被拒绝（目标键被标记为只读，如 Env.* 或发布版下的 Dev.* 键）
     */
    RejectedReadOnly,
};
