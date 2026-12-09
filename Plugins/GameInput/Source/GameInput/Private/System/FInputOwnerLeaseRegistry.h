/**
 * @file FInputOwnerLeaseRegistry.h
 * @brief 蓝图宿主弱引用租约追踪与过期巡检私有注册表声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "UObject/WeakObjectPtrTemplates.h"

class UObject;

/**
 * @brief 统一管理 Context / LayerSuspend / Mode 三类蓝图宿主弱引用租约的私有注册表
 */
class FInputOwnerLeaseRegistry {
public:
    /**
     * @brief 登记一条上下文租约与宿主的绑定关系
     * @param Owner 宿主 UObject 指针
     * @param Handle 上下文租约句柄
     */
    void TrackContext(UObject* Owner, FInputContextHandle Handle);

    /**
     * @brief 登记一条层屏障租约与宿主的绑定关系
     * @param Owner 宿主 UObject 指针
     * @param Handle 层屏障句柄
     */
    void TrackLayerSuspend(UObject* Owner, FInputLayerSuspendHandle Handle);

    /**
     * @brief 登记一条输入模式租约与宿主的绑定关系
     * @param Owner 宿主 UObject 指针
     * @param Handle 输入模式句柄
     */
    void TrackMode(UObject* Owner, FInputModeHandle Handle);

    /**
     * @brief 移除指定的上下文宿主绑定记录
     * @param Handle 上下文租约句柄
     */
    void UntrackContext(FInputContextHandle Handle);

    /**
     * @brief 移除指定的层屏障宿主绑定记录
     * @param Handle 层屏障句柄
     */
    void UntrackLayerSuspend(FInputLayerSuspendHandle Handle);

    /**
     * @brief 移除指定的输入模式宿主绑定记录
     * @param Handle 输入模式句柄
     */
    void UntrackMode(FInputModeHandle Handle);

    /**
     * @brief 判断三类宿主追踪表是否全部为空
     * @return 全部为空返回 true
     */
    [[nodiscard]] bool IsEmpty() const noexcept;

    /**
     * @brief 只读统计当前宿主已失效但尚未回收的租约数量
     * @return 失效租约总数
     */
    [[nodiscard]] int32 CountExpired() const noexcept;

    /**
     * @brief 收集并移除所有宿主已失效的过期租约句柄
     * @param OutContexts 输出过期上下文句柄数组
     * @param OutSuspends 输出过期层屏障句柄数组
     * @param OutModes 输出过期输入模式句柄数组
     */
    void DrainExpired(
        TArray<FInputContextHandle>& OutContexts,
        TArray<FInputLayerSuspendHandle>& OutSuspends,
        TArray<FInputModeHandle>& OutModes
    );

    /**
     * @brief 清空全部追踪记录
     */
    void Reset();

private:
    template <typename THandle>
    struct TOwnerLease {
        TWeakObjectPtr<UObject> OwnerWeak;
        THandle Handle;
    };

private:
    TArray<TOwnerLease<FInputContextHandle>> ContextLeases;
    TArray<TOwnerLease<FInputLayerSuspendHandle>> SuspendLeases;
    TArray<TOwnerLease<FInputModeHandle>> ModeLeases;
};
