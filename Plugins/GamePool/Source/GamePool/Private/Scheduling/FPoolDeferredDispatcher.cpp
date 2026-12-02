/**
 * @file FPoolDeferredDispatcher.cpp
 * @brief 跨线程无锁延迟归还内部调度控制器实现
 */

#include "Scheduling/FPoolDeferredDispatcher.h"

#include "Core/PoolErrorCodes.h"
#include "GameFramework/Actor.h"
#include "Handle/FPoolGenerationTracker.h"
#include "Managers/FActorPoolManager.h"
#include "Managers/FUObjectPoolManager.h"

/**
 * @brief 在子系统初始化期于堆上分配无锁环形缓冲并打开接收门控
 */
void FPoolDeferredDispatcher::Initialize() {
    if (!ReleaseBuffer.IsValid()) {
        ReleaseBuffer = MakeUnique<FRingBufferType>();
    }
    bAccepting.store(true, std::memory_order_release);
}

/**
 * @brief 关闭入队接收门控（保留环形缓冲内存至所有工作线程强引用退出后随析构释放）
 */
void FPoolDeferredDispatcher::Deinitialize() {
    bAccepting.store(false, std::memory_order_release);
}

/**
 * @brief 异步延时将 Actor 加入无锁归还队列（多线程安全，自动快照当前借出世代号防陈旧条目劫持）
 * @param Actor 待归还的目标 Actor 实例
 * @param GenerationTracker 世代追踪器只读引用
 * @return 成功入队返回 Success，队列满/已停机或 Actor 无效返回 Failure
 */
TGameStatusResult<void> FPoolDeferredDispatcher::EnqueueDeferredRelease(
    AActor* Actor,
    const FPoolGenerationTracker& GenerationTracker
) {
    if (Actor == nullptr || !IsValid(Actor)) {
        return TGameStatusResult<void>::Failure(
            FGameError::Make(Game::ModuleId::Pool, Game::PoolErrorCodes::InvalidInstance, TEXT("Actor is null or pending kill"))
        );
    }
    if (!bAccepting.load(std::memory_order_acquire) || !ReleaseBuffer.IsValid()) {
        return TGameStatusResult<void>::Failure(
            FGameError::Make(Game::ModuleId::Pool, Game::PoolErrorCodes::InvalidContext, TEXT("Deferred release dispatcher is not accepting"))
        );
    }
    const uint32 ExpectedGeneration = GenerationTracker.FindGeneration(Actor);
    if (!ReleaseBuffer->Emplace(FDeferredReleaseEntry{FWeakObjectPtr(Actor), ExpectedGeneration, true})) {
        return TGameStatusResult<void>::Failure(
            FGameError::Make(Game::ModuleId::Pool, Game::PoolErrorCodes::DeferredQueueFull, TEXT("Deferred release ring buffer is full or uninitialized"))
        );
    }
    return TGameStatusResult<void>::Success();
}

/**
 * @brief 异步延时将纯 UObject 加入无锁归还队列（多线程安全，拒绝 AActor 并自动快照当前借出世代号）
 * @param Object 待归还的目标 UObject 实例
 * @param GenerationTracker 世代追踪器只读引用
 * @return 成功入队返回 Success，队列满/已停机、对象无效或为 AActor 返回 Failure
 */
TGameStatusResult<void> FPoolDeferredDispatcher::EnqueueDeferredRelease(
    UObject* Object,
    const FPoolGenerationTracker& GenerationTracker
) {
    if (Object == nullptr || !IsValid(Object)) {
        return TGameStatusResult<void>::Failure(
            FGameError::Make(Game::ModuleId::Pool, Game::PoolErrorCodes::InvalidInstance, TEXT("UObject is null or marked as garbage"))
        );
    }
    if (Object->IsA<AActor>()) {
        return TGameStatusResult<void>::Failure(
            FGameError::Make(Game::ModuleId::Pool, Game::PoolErrorCodes::InvalidClass, TEXT("AActor instances must use ReleaseActorDeferred"))
        );
    }
    if (!bAccepting.load(std::memory_order_acquire) || !ReleaseBuffer.IsValid()) {
        return TGameStatusResult<void>::Failure(
            FGameError::Make(Game::ModuleId::Pool, Game::PoolErrorCodes::InvalidContext, TEXT("Deferred release dispatcher is not accepting"))
        );
    }
    const uint32 ExpectedGeneration = GenerationTracker.FindGeneration(Object);
    if (!ReleaseBuffer->Emplace(FDeferredReleaseEntry{FWeakObjectPtr(Object), ExpectedGeneration, false})) {
        return TGameStatusResult<void>::Failure(
            FGameError::Make(Game::ModuleId::Pool, Game::PoolErrorCodes::DeferredQueueFull, TEXT("Deferred release ring buffer is full or uninitialized"))
        );
    }
    return TGameStatusResult<void>::Success();
}

/**
 * @brief 在 GameThread 分步批量收割延迟归还队列中的 Actor 与 UObject（严格校验世代一致，仅统计实际成功归还数）
 * @param ActorManager Actor 池管理器引用
 * @param ObjectManager UObject 池管理器引用
 * @param GenerationTracker 世代追踪器只读引用
 * @param MaxProcessCount 本次最大成功归还配额（<=0 直接返回 0）
 * @return 实际成功归还入池的实例总数
 */
int32 FPoolDeferredDispatcher::ProcessDeferredReleases(
    FActorPoolManager& ActorManager,
    FUObjectPoolManager& ObjectManager,
    const FPoolGenerationTracker& GenerationTracker,
    const int32 MaxProcessCount
) {
    TRACE_CPUPROFILER_EVENT_SCOPE(GamePool_ProcessDeferredReleases);

    if (MaxProcessCount <= 0 || !bAccepting.load(std::memory_order_acquire) || !ReleaseBuffer.IsValid()) {
        return 0;
    }

    int32 ProcessedCount = 0;
    FDeferredReleaseEntry Entry;
    while (ProcessedCount < MaxProcessCount && ReleaseBuffer->Dequeue(Entry)) {
        if (Entry.ExpectedGeneration == 0u || !GenerationTracker.ValidateGeneration(Entry.ObjectWeak, Entry.ExpectedGeneration)) {
            continue;
        }
        UObject* RawObject = Entry.ObjectWeak.Get();
        if (!IsValid(RawObject)) {
            continue;
        }
        const TGameStatusResult<void> ReleaseResult = Entry.bIsActor
            ? ActorManager.ReleaseActor(Cast<AActor>(RawObject))
            : ObjectManager.ReleaseObject(RawObject);
        if (ReleaseResult.IsSuccess()) {
            ++ProcessedCount;
        }
    }
    return ProcessedCount;
}

/**
 * @brief 查询延迟归还队列当前近似待处理条目数
 * @return 近似积压条目数
 */
int32 FPoolDeferredDispatcher::GetPendingCount() const noexcept {
    if (!bAccepting.load(std::memory_order_acquire) || !ReleaseBuffer.IsValid()) {
        return 0;
    }
    return static_cast<int32>(ReleaseBuffer->Num());
}
