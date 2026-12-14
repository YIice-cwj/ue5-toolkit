/**
 * @file FConfigVariant.h
 * @brief 配置类型擦除变体定义与强类型写入结果码（标量零堆分配，FString 按字符串成员常规分配）
 */

#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Misc/TVariant.h"

#include <type_traits>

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
 * @brief 编译期获取受限配置类型的可读名称静态字面量
 * @tparam T 支持的配置值类型
 * @return 类型名字面量
 */
template <typename T>
[[nodiscard]] constexpr const TCHAR* GetConfigTypeName() noexcept {
    if constexpr (std::is_same_v<T, bool>) {
        return TEXT("bool");
    } else if constexpr (std::is_same_v<T, int32>) {
        return TEXT("int32");
    } else if constexpr (std::is_same_v<T, int64>) {
        return TEXT("int64");
    } else if constexpr (std::is_same_v<T, float>) {
        return TEXT("float");
    } else if constexpr (std::is_same_v<T, double>) {
        return TEXT("double");
    } else if constexpr (std::is_same_v<T, FString>) {
        return TEXT("FString");
    } else if constexpr (std::is_same_v<T, FName>) {
        return TEXT("FName");
    } else if constexpr (std::is_same_v<T, FVector>) {
        return TEXT("FVector");
    } else if constexpr (std::is_same_v<T, FRotator>) {
        return TEXT("FRotator");
    } else if constexpr (std::is_same_v<T, FGameplayTag>) {
        return TEXT("FGameplayTag");
    } else {
        return TEXT("未知类型");
    }
}

/**
 * @brief 获取变体当前承载的具体类型名静态字面量（零堆分配）
 * @param InVariant 源配置变体
 * @return 类型名字面量（如 TEXT("bool")、TEXT("int32")、TEXT("FString") 等）
 */
[[nodiscard]] inline const TCHAR* GetVariantTypeName(const FConfigVariant& InVariant) noexcept {
    const TCHAR* TypeName = TEXT("未知类型");
    Visit([&TypeName](const auto& Stored) {
        using FStoredType = std::decay_t<decltype(Stored)>;
        TypeName = GetConfigTypeName<FStoredType>();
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

    /**
     * @brief 写入被拒绝（目标键已以其他值类型注册，禁止运行时变更既有键的值类型）
     */
    RejectedTypeMismatch,

    /**
     * @brief 写入被拒绝（配置键名无效，如 NAME_None）
     */
    RejectedInvalidKey,
};
