/**
 * @file FGameCoroStateBase.h
 * @brief C++20 协程跨线程共享状态基类声明（解耦外部任务句柄与底层 coroutine_handle 生命周期）
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FCancellationToken.h"
#include "Async/GameCoroTypes.h"
#include "HAL/CriticalSection.h"
#include "Templates/Function.h"
#include "Types/FGameError.h"
#include "UObject/WeakObjectPtrTemplates.h"

#include <atomic>
#include <coroutine>

class FGameCoroSuspensionGuard;
class UObject;

/**
 * @brief 协程跨线程引用计数共享状态基类（承载取消分发、挂起守卫追踪与完成回调列表）
 */
class GAMECORE_API FGameCoroStateBase : public TSharedFromThis<FGameCoroStateBase, ESPMode::ThreadSafe> {
public:
    using FCompletionCallback = TFunction<void(EGameCoroStatus)>;

public:
    FGameCoroStateBase() = default;
    virtual ~FGameCoroStateBase();

    FGameCoroStateBase(const FGameCoroStateBase&) = delete;
    FGameCoroStateBase& operator=(const FGameCoroStateBase&) = delete;

    /**
     * @brief 绑定宿主 UObject 生命周期守卫与外部取消令牌，并建立推送式取消联动
     * @param InOwner 宿主对象弱引用
     * @param bInHasOwner 是否启用宿主存活强制校验
     * @param InToken 外部协同取消令牌
     */
    void BindExecutionContext(
        TWeakObjectPtr<UObject> InOwner,
        bool bInHasOwner,
        FCancellationToken InToken
    );

    /**
     * @brief 主动请求取消当前运行中的协程；若正处于挂起点则立即唤醒守卫自毁协程帧
     * @return 首次成功触发取消请求返回 true；若已进入终态或已请求取消则返回 false
     */
    bool RequestCancel() noexcept;

    /**
     * @brief 注册当前挂起状态的守卫弱引用（若协程已取消或外部令牌已触发，返回 false 避免继续挂起）
     * @param InGuard 挂起守卫共享引用
     * @return 注册成功返回 true，已处于取消态返回 false
     */
    [[nodiscard]] bool RegisterSuspensionGuard(const TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe>& InGuard);

    /**
     * @brief 注销当前挂起守卫
     * @param InGuard 待注销守卫指针
     */
    void UnregisterSuspensionGuard(const FGameCoroSuspensionGuard* InGuard);

    /**
     * @brief 查询当前协程是否已被请求取消或绑定宿主已销毁失效
     * @return 应当立即中止并销毁协程帧返回 true
     */
    [[nodiscard]] bool ShouldAbort() const noexcept;

    /**
     * @brief 查询销毁协程帧时是否需要保证在 GameThread 执行（绑定了 UObject 宿主时启用）
     * @return 要求在 GameThread 销毁返回 true
     */
    [[nodiscard]] bool RequiresGameThreadDestroy() const noexcept {
        return bHasOwnerGuard.load(std::memory_order_acquire);
    }

    /**
     * @brief 获取当前协程的生命周期状态
     * @return 状态枚举值
     */
    [[nodiscard]] EGameCoroStatus GetStatus() const noexcept {
        return Status.load(std::memory_order_acquire);
    }

    /**
     * @brief 将协程状态原子标记为已取消并出锁派发所有完成回调
     * @return 首次进入终态返回 true
     */
    bool MarkCancelled();

    /**
     * @brief 注册当协程到达终态（Completed 或 Cancelled）时执行的回调（若已处于终态则出锁立即执行）
     * @param InCallback 终态回调闭包
     */
    void AddCompletionCallback(FCompletionCallback InCallback);

protected:
    /**
     * @brief 在 StateLock 保护下原子检查运行态、执行状态提交回调并切入 Completed，随后出锁派发完成回调（若遇取消竞态则自动转调 MarkCancelled）
     * @param CommitUnderLock 持锁期间提交结果负载的回调
     * @return 成功转换并完成 Completed 发布返回 true
     */
    bool CompleteTransition(TFunctionRef<void()> CommitUnderLock);

    /**
     * @brief 将 void 协程状态原子标记为已完成并出锁派发所有完成回调
     * @return 首次进入终态返回 true
     */
    bool MarkCompletedProtected();

public:
    /**
     * @brief 统一销毁协程帧并将状态置为已取消（先销毁帧再标终态，若需 GameThread 亲和且当前在后台线程则自动切回主线程执行）
     * @param InState 协程共享状态引用
     * @param InHandle 待销毁协程句柄
     */
    static void DestroyCoroFrameAndCancel(
        TSharedRef<FGameCoroStateBase, ESPMode::ThreadSafe> InState,
        std::coroutine_handle<> InHandle
    ) noexcept;

    /**
     * @brief 构造统一的中文取消错误信息
     * @return 标准 FGameError
     */
    [[nodiscard]] static FGameError MakeCancelledError();

    /**
     * @brief 构造统一的中文未完成错误信息
     * @return 标准 FGameError
     */
    [[nodiscard]] static FGameError MakeNotCompletedError();

    /**
     * @brief 构造统一的中文结果已消费错误信息（TakeResult() 提取后重复调用 GetResult/TakeResult 时返回）
     * @return 标准 FGameError
     */
    [[nodiscard]] static FGameError MakeResultConsumedError();

protected:
    /**
     * @brief 在锁外注销外部令牌回调并派发终态回调列表
     * @param FinalStatus 最终生命周期状态
     * @param LocalCallbacks 待派发回调列表
     * @param LocalReg 待注销的外部令牌监听句柄
     */
    static void DispatchCompletionOutOfLock(
        EGameCoroStatus FinalStatus,
        TArray<FCompletionCallback> LocalCallbacks,
        FCancellationTokenRegistration LocalReg
    );

protected:
    mutable FCriticalSection StateLock;
    TWeakObjectPtr<UObject> OwnerWeak;
    FCancellationToken ExternalToken;
    FCancellationTokenRegistration ExternalTokenReg;
    TArray<FCompletionCallback> CompletionCallbacks;
    std::atomic<EGameCoroStatus> Status{EGameCoroStatus::Running};
    std::atomic<bool> bCancelRequested{false};
    std::atomic<bool> bHasOwnerGuard{false};
    std::atomic<bool> bHasExternalToken{false};
    TWeakPtr<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> CurrentSuspensionGuard;
    bool bOwnerNullAtBind = false;
};
