/**
 * @file FNotificationDispatcher.h
 * @brief 通知 FIFO 调度器（基于环形缓冲 TDeque 与唯一 Drainer 选举，支持按源实例隔离及全局共享）
 */

#pragma once

#include "CoreMinimal.h"
#include "Containers/Deque.h"
#include "HAL/CriticalSection.h"
#include "Templates/Function.h"

/**
 * @brief 串行化状态观察者与配置变更通知的 FIFO 调度器
 *
 * 设计要点：
 * - 支持每个状态源（FConfigRegistry / FObserverState）各自持有独立调度器实例，
 *   从源头消除跨源跨线程 Drainer 劫持与全局单队列串行瓶颈；
 * - 内部采用连续环形缓冲区 TDeque，稳态零节点堆内存分配。
 */
class GAMECORE_API FNotificationDispatcher {
public:
    FNotificationDispatcher() = default;
    ~FNotificationDispatcher() = default;

    FNotificationDispatcher(const FNotificationDispatcher&) = delete;
    FNotificationDispatcher& operator=(const FNotificationDispatcher&) = delete;
    FNotificationDispatcher(FNotificationDispatcher&&) = delete;
    FNotificationDispatcher& operator=(FNotificationDispatcher&&) = delete;

    /**
     * @brief 获取进程级默认共享调度器（供需要全局串行化的场景复用）
     * @return 默认调度器引用
     */
    [[nodiscard]] static FNotificationDispatcher& Get();

    /**
     * @brief 将通知追加到 FIFO 队列并选举唯一 Drainer
     * @param InNotification 锁外执行的通知闭包
     * @return 当前线程当选为 Drainer 返回 true，调用者释放源状态锁后必须调用 Drain()
     */
    [[nodiscard]] bool Enqueue(TFunction<void()> InNotification);

    /**
     * @brief 由当选 Drainer 按 FIFO 顺序逐条执行通知，重入与并发生产仅追加队列
     */
    void Drain();

private:
    FCriticalSection QueueMutex;
    TDeque<TFunction<void()>> Notifications;
    bool bDispatching = false;
};
