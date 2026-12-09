/**
 * @file FInputContextStack.h
 * @brief 纯 C++ IMC 分层上下文栈、引用计数聚合与层屏障屏蔽策略内核声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Containers/TSlotMap.h"
#include "Core/GameInputTypes.h"

/**
 * @brief 输入上下文租约申请描述（纯数据，不持有 UObject 指针）
 */
struct GAMEINPUT_API FInputContextRequest {
    /**
     * @brief 子系统分配的非零上下文键标识
     */
    uint32 ContextKey = 0;

    /**
     * @brief 语义层级基础优先级
     */
    int32 LayerPriority = 0;

    /**
     * @brief 同层级内部微调优先级偏移
     */
    int32 SubPriority = 0;

    /**
     * @brief 诊断来源标识名称
     */
    FName DebugOwner = NAME_None;
};

/**
 * @brief 按 ContextKey 聚合后的生效上下文条目
 */
struct GAMEINPUT_API FInputContextEffectiveEntry {
    /**
     * @brief 聚合对应的上下文键标识
     */
    uint32 ContextKey = 0;

    /**
     * @brief 非屏蔽租约中计算得到的最高有效优先级
     */
    int32 EffectivePriority = 0;

    /**
     * @brief 未被层屏障屏蔽的活跃租约数量
     */
    int32 ActiveRefCount = 0;

    /**
     * @brief 登记总租约数量（含处于挂起状态的租约）
     */
    int32 TotalRefCount = 0;

    /**
     * @brief 是否全部租约均处于层屏障挂起状态
     */
    bool bSuspended = false;

    /**
     * @brief 当前主导该条目的来源诊断名
     */
    FName TopDebugOwner = NAME_None;
};

/**
 * @brief 纯 C++ IMC 分层上下文栈策略内核（零 UWorld、零 Slate、零 UObject 依赖）
 */
class GAMEINPUT_API FInputContextStack {
public:
    /**
     * @brief 申请一个输入上下文租约
     * @param Request 上下文键、层级、偏移优先级与诊断名
     * @return 成功返回有效 64 位代际句柄；ContextKey 为 0 时返回无效句柄
     */
    [[nodiscard]] FInputContextHandle Acquire(const FInputContextRequest& Request);

    /**
     * @brief 幂等释放一个上下文租约句柄
     * @param Handle 待释放租约句柄
     * @param OutReleasedContextKey 可选输出被释放租约关联的 ContextKey
     * @return 成功释放活跃租约返回 true，无效或已释放返回 false
     */
    bool Release(FInputContextHandle Handle, uint32* OutReleasedContextKey = nullptr);

    /**
     * @brief 检查上下文租约句柄当前是否仍处于活跃状态
     * @param Handle 待校验句柄
     * @return 活跃有效返回 true
     */
    [[nodiscard]] bool IsHandleActive(FInputContextHandle Handle) const noexcept;

    /**
     * @brief 申请层屏障挂起（屏蔽 LayerPriority <= MaxBlockedLayer 的所有租约）
     * @param MaxBlockedLayer 最大被屏蔽层级优先级阈值
     * @return 64 位层屏障代际句柄
     */
    [[nodiscard]] FInputLayerSuspendHandle SuspendLayersUpTo(int32 MaxBlockedLayer);

    /**
     * @brief 幂等解除指定层屏障挂起句柄
     * @param Handle 层屏障句柄
     * @return 成功解除活跃屏障返回 true
     */
    bool ReleaseLayerSuspend(FInputLayerSuspendHandle Handle);

    /**
     * @brief 检查层屏障句柄当前是否有效
     * @param Handle 层屏障句柄
     * @return 活跃有效返回 true
     */
    [[nodiscard]] bool IsSuspendHandleActive(FInputLayerSuspendHandle Handle) const noexcept;

    /**
     * @brief 查询当前是否存在激活中的层屏障屏蔽
     * @return 存在至少一个活跃层屏障返回 true
     */
    [[nodiscard]] bool HasActiveLayerSuspend() const noexcept;

    /**
     * @brief 获取当前重叠层屏障中的最大被屏蔽层级阈值
     * @return 最大被屏蔽层级阈值（无活跃屏障时返回 MIN_int32）
     */
    [[nodiscard]] int32 GetMaxSuspendedLayer() const noexcept;

    /**
     * @brief 获取当前登记的总活跃租约数量
     * @return 活跃租约数量
     */
    [[nodiscard]] int32 GetActiveLeaseCount() const noexcept {
        return LeaseSlots.Num();
    }

    /**
     * @brief 统计指定 ContextKey 当前在栈中持有的活跃租约数量（含被挂起租约）
     * @param ContextKey 上下文键标识
     * @return 关联的活跃租约总数
     */
    [[nodiscard]] int32 GetContextKeyLeaseCount(uint32 ContextKey) const noexcept;

    /**
     * @brief 按 ContextKey 聚合计算当前生效上下文集合（按有效优先级降序、ContextKey 升序排序）
     * @return 聚合后的上下文条目数组
     */
    [[nodiscard]] TArray<FInputContextEffectiveEntry> BuildEffectiveSet() const;

    /**
     * @brief 清空全部上下文租约与层屏障状态
     */
    void Reset();

private:
    struct FContextLeaseRecord {
        uint64 Sequence = 0u;
        FInputContextRequest Request;
    };

    struct FSuspendRecord {
        int32 MaxBlockedLayer = 0;
    };

private:
    TSlotMap<FContextLeaseRecord, FInputContextTag> LeaseSlots;
    TSlotMap<FSuspendRecord, FInputLayerSuspendTag> SuspendSlots;
    uint64 NextSequence = 1u;
};
