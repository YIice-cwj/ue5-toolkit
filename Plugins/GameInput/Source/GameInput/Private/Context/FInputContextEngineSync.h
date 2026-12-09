/**
 * @file FInputContextEngineSync.h
 * @brief IMC 资产槽位表管理与 EnhancedInput 引擎差量同步私有协调器声明
 */

#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectPtr.h"

class FInputContextStack;
class UEnhancedInputLocalPlayerSubsystem;
class UInputMappingContext;

/**
 * @brief 封装 ContextKey 槽位复用、空闲回收与 EnhancedInput 引擎差量同步的私有协调器
 */
class FInputContextEngineSync {
public:
    /**
     * @brief 在资产表中查找或复用空闲槽位注册 IMC，返回 1 起始的 ContextKey
     * @param AssetTable 宿主子系统持有的 GC 强引用资产表
     * @param Context 目标输入映射上下文资产
     * @return 非零上下文键标识
     */
    uint32 RegisterOrFindKey(
        TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
        UInputMappingContext* Context
    );

    /**
     * @brief 若指定 ContextKey 已无租约且未挂载至引擎，则释放其资产表槽位并入空闲池
     * @param AssetTable 宿主子系统持有的 GC 强引用资产表
     * @param Stack 上下文策略栈
     * @param ContextKey 上下文键标识
     */
    void ReleaseUnusedSlot(
        TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
        const FInputContextStack& Stack,
        uint32 ContextKey
    );

    /**
     * @brief 扫描并回收所有已无租约且未挂载至引擎的资产表槽位
     * @param AssetTable 宿主子系统持有的 GC 强引用资产表
     * @param Stack 上下文策略栈
     */
    void ReleaseAllUnusedSlots(
        TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
        const FInputContextStack& Stack
    );

    /**
     * @brief 将上下文策略栈的有效集合差量同步至 EnhancedInput 子系统
     * @param AssetTable 宿主子系统持有的 GC 强引用资产表
     * @param Stack 上下文策略栈
     * @param EnhancedInputSub 目标本地玩家 EnhancedInput 子系统
     * @param bIgnorePressedKeys 增删上下文时是否忽略当前按住按键直到松开
     * @return 若 PlayerInput 尚未就绪且存在活跃租约需要延迟重放返回 true
     */
    bool SyncToEngine(
        const TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
        const FInputContextStack& Stack,
        UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub,
        bool bIgnorePressedKeys
    );

    /**
     * @brief 从 EnhancedInput 子系统卸除当前已记录挂载的所有 IMC
     * @param AssetTable 宿主子系统持有的 GC 强引用资产表
     * @param EnhancedInputSub 目标本地玩家 EnhancedInput 子系统
     * @param bIgnorePressedKeys 卸除时是否忽略当前按住按键直到松开
     */
    void RemoveAllApplied(
        const TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
        UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub,
        bool bIgnorePressedKeys
    ) const;

    /**
     * @brief 仅清空已下发优先级缓存（不调用引擎移除，用于 PlayerController 重建后全量重放）
     */
    void InvalidateAppliedCache() noexcept {
        AppliedContextPriorities.Reset();
    }

    /**
     * @brief 查询当前是否仍有记录在案的已挂载上下文
     * @return 存在至少一条已挂载上下文返回 true
     */
    [[nodiscard]] bool HasAppliedContexts() const noexcept {
        return !AppliedContextPriorities.IsEmpty();
    }

    /**
     * @brief 重置空闲槽位池与已下发优先级记录
     */
    void Reset();

private:
    [[nodiscard]] static UInputMappingContext* ResolveValidAsset(
        const TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
        uint32 ContextKey
    );

private:
    TArray<uint32> FreeIndices;
    TMap<uint32, int32> AppliedContextPriorities;
};
