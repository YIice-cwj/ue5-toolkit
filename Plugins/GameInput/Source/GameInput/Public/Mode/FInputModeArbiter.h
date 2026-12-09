/**
 * @file FInputModeArbiter.h
 * @brief 纯 C++ 输入模式与光标多源仲裁器策略内核声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"

/**
 * @brief 纯 C++ 输入模式与光标多源仲裁器（按优先级降序、同优先级后进先出，支持 Dirty Diff）
 */
class GAMEINPUT_API FInputModeArbiter {
public:
    /**
     * @brief 设置无任何活跃租约时回落的默认基础模式状态
     * @param InBaseState 基础输入模式状态
     */
    void SetBaseMode(const FGameInputModeState& InBaseState);

    /**
     * @brief 获取当前配置的基础回落模式状态
     * @return 基础模式状态常量引用
     */
    [[nodiscard]] const FGameInputModeState& GetBaseMode() const noexcept {
        return BaseState;
    }

    /**
     * @brief 申请一个输入模式租约
     * @param Desc 模式状态、仲裁优先级与诊断来源描述
     * @return 64 位输入模式租约代际句柄
     */
    [[nodiscard]] FInputModeHandle Acquire(const FGameInputModeDesc& Desc);

    /**
     * @brief 幂等释放一个输入模式租约
     * @param Handle 待释放模式句柄
     * @return 成功释放活跃租约返回 true
     */
    bool Release(FInputModeHandle Handle);

    /**
     * @brief 检查指定输入模式租约句柄是否仍活跃
     * @param Handle 待检查句柄
     * @return 活跃有效返回 true
     */
    [[nodiscard]] bool IsHandleActive(FInputModeHandle Handle) const noexcept;

    /**
     * @brief 获取当前活跃输入模式租约数量
     * @return 活跃租约总数
     */
    [[nodiscard]] int32 GetActiveLeaseCount() const noexcept {
        return ActiveLeaseCount;
    }

    /**
     * @brief 纯只读计算当前应生效的最终输入模式状态
     * @return 合成后的输入模式状态
     */
    [[nodiscard]] FGameInputModeState Evaluate() const;

    /**
     * @brief 计算并在结果与上次已提交状态不一致时输出新状态（Dirty Diff）
     * @param OutState 输出变更后的新状态
     * @return 相对上次提交状态发生变化返回 true，完全一致返回 false
     */
    bool EvaluateIfChanged(FGameInputModeState& OutState);

    /**
     * @brief 强制标记已提交状态失效（用于 PlayerController 重建后强制重放）
     */
    void InvalidateCommittedState() noexcept {
        bHasCommittedState = false;
    }

    /**
     * @brief 清空全部租约与提交状态记录（保留基础回落配置）
     */
    void Reset();

private:
    struct FModeSlot {
        uint32 Generation = 1u;
        bool bActive = false;
        uint64 Sequence = 0u;
        FGameInputModeDesc Desc;
    };

private:
    FGameInputModeState BaseState;
    FGameInputModeState LastCommittedState;
    bool bHasCommittedState = false;
    TArray<FModeSlot> Slots;
    TArray<uint32> FreeIndices;
    int32 ActiveLeaseCount = 0;
    uint64 NextSequence = 1u;
};
