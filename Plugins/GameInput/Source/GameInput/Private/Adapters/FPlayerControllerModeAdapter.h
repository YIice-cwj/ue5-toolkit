/**
 * @file FPlayerControllerModeAdapter.h
 * @brief PlayerController 输入模式与光标下发私有适配器声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "UObject/WeakObjectPtrTemplates.h"

class APlayerController;

/**
 * @brief 将仲裁结果下发至 APlayerController 的私有适配器（处理分屏 Player 0 光标约束与忽略计数边沿）
 */
class FPlayerControllerModeAdapter {
public:
    /**
     * @brief 将有效模式状态应用到目标 PlayerController
     * @param PlayerController 目标本地玩家控制器
     * @param State 合成后的有效模式状态
     * @param bIsPlayerZero 是否为首个本地玩家（ControllerId / Index == 0）
     * @param bEnforcePlayerZeroCursorOnly 是否仅允许 Player 0 驱动视口光标显示
     * @param bOutCursorSuppressed 输出非 Player 0 光标请求是否被抑制
     */
    void Apply(
        APlayerController* PlayerController,
        const FGameInputModeState& State,
        bool bIsPlayerZero,
        bool bEnforcePlayerZeroCursorOnly,
        bool& bOutCursorSuppressed
    );

    /**
     * @brief 清空内部追踪的 Controller 与忽略边沿状态（用于切换驱动或 Reset）
     */
    void Reset();

private:
    TWeakObjectPtr<APlayerController> LastControllerWeak;
    bool bHasAppliedInputMode = false;
    EGameInputMode AppliedMode = EGameInputMode::GameOnly;
    bool bAppliedShowMouseCursor = false;
    EMouseLockMode AppliedMouseLockMode = EMouseLockMode::LockAlways;
    bool bAppliedHideCursorDuringCapture = true;
    bool bAppliedIgnoreMove = false;
    bool bAppliedIgnoreLook = false;
};
