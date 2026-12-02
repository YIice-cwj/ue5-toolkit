/**
 * @file FPoolDeferredDispatcher.h
 * @brief 跨线程无锁延迟归还内部调度控制器（单队列堆分配、世代校验防重借劫持、Vyukov MPMC 安全入队）
 */

#pragma once

#include <atomic>

#include "CoreMinimal.h"
#include "Containers/TLockFreeRingBuffer.h"
#include "Templates/UniquePtr.h"
#include "Types/TGameResult.h"
#include "UObject/WeakObjectPtr.h"

class AActor;
class UObject;
class FActorPoolManager;
class FUObjectPoolManager;
class FPoolGenerationTracker;

/**
 * @brief 跨线程无锁延迟归还调度控制器（携带借出世代校验，停机时先关闭接收门控、随实现体安全销毁缓冲）
 */
class FPoolDeferredDispatcher {
private:
    struct FDeferredReleaseEntry {
        FWeakObjectPtr ObjectWeak;
        uint32 ExpectedGeneration = 0u;
        bool bIsActor = false;
    };

    static constexpr uint32 BufferCapacity = 1024u;
    using FRingBufferType = TLockFreeRingBuffer<FDeferredReleaseEntry, BufferCapacity>;

public:
    FPoolDeferredDispatcher() = default;
    ~FPoolDeferredDispatcher() = default;

    FPoolDeferredDispatcher(const FPoolDeferredDispatcher&) = delete;
    FPoolDeferredDispatcher& operator=(const FPoolDeferredDispatcher&) = delete;

    /**
     * @brief 在子系统初始化期于堆上分配无锁环形缓冲并打开接收门控
     */
    void Initialize();

    /**
     * @brief 关闭入队接收门控（保留环形缓冲内存至所有工作线程强引用退出后随析构释放）
     */
    void Deinitialize();

    /**
     * @brief 异步延时将 Actor 加入无锁归还队列（多线程安全，自动快照当前借出世代号防陈旧条目劫持）
     * @param Actor 待归还的目标 Actor 实例
     * @param GenerationTracker 世代追踪器只读引用
     * @return 成功入队返回 Success，队列满/已停机或 Actor 无效返回 Failure
     */
    [[nodiscard]] TGameStatusResult<void> EnqueueDeferredRelease(
        AActor* Actor,
        const FPoolGenerationTracker& GenerationTracker
    );

    /**
     * @brief 异步延时将纯 UObject 加入无锁归还队列（多线程安全，拒绝 AActor 并自动快照当前借出世代号）
     * @param Object 待归还的目标 UObject 实例
     * @param GenerationTracker 世代追踪器只读引用
     * @return 成功入队返回 Success，队列满/已停机、对象无效或为 AActor 返回 Failure
     */
    [[nodiscard]] TGameStatusResult<void> EnqueueDeferredRelease(
        UObject* Object,
        const FPoolGenerationTracker& GenerationTracker
    );

    /**
     * @brief 在 GameThread 分步批量收割延迟归还队列中的 Actor 与 UObject（严格校验世代一致，仅统计实际成功归还数）
     * @param ActorManager Actor 池管理器引用
     * @param ObjectManager UObject 池管理器引用
     * @param GenerationTracker 世代追踪器只读引用
     * @param MaxProcessCount 本次最大成功归还配额（<=0 直接返回 0）
     * @return 实际成功归还入池的实例总数
     */
    int32 ProcessDeferredReleases(
        FActorPoolManager& ActorManager,
        FUObjectPoolManager& ObjectManager,
        const FPoolGenerationTracker& GenerationTracker,
        int32 MaxProcessCount = 64
    );

    /**
     * @brief 查询延迟归还队列当前近似待处理条目数
     * @return 近似积压条目数
     */
    [[nodiscard]] int32 GetPendingCount() const noexcept;

private:
    TUniquePtr<FRingBufferType> ReleaseBuffer;
    std::atomic<bool> bAccepting{false};
};
