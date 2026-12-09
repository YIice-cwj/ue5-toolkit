/**
 * @file FEnhancedInputModeAdapter.h
 * @brief EnhancedInput 输入模式标签同步私有适配器声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"

class UEnhancedInputLocalPlayerSubsystem;

/**
 * @brief 将 FGameInputModeState::ModeTags 差量同步到 EnhancedInput 输入模式标签的私有适配器
 */
class FEnhancedInputModeAdapter {
public:
    /**
     * @brief 差量应用输入模式标签到目标 EnhancedInput 子系统
     * @param EnhancedInputSubsystem 目标本地玩家 EnhancedInput 子系统
     * @param State 合成后的有效输入模式状态
     */
    void Apply(UEnhancedInputLocalPlayerSubsystem* EnhancedInputSubsystem, const FGameInputModeState& State);

    /**
     * @brief 从目标 EnhancedInput 子系统移除已同步的模式标签并重置状态
     * @param EnhancedInputSubsystem 目标本地玩家 EnhancedInput 子系统
     */
    void Reset(UEnhancedInputLocalPlayerSubsystem* EnhancedInputSubsystem);

private:
    FGameplayTagContainer LastAppliedTags;
};
