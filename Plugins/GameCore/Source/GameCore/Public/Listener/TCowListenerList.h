/**
 * @file TCowListenerList.h
 * @brief 线程安全写时复制（COW）订阅者列表模板（每订阅项原子活跃守卫 + 锁外析构，防 UAF 与重入自死锁）
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"

#include <atomic>

/**
 * @brief 线程安全写时复制订阅者列表模板
 *
 * 设计契约：
 * - 所有写入路径（Add / Remove / RemoveIf / Reset）均在写锁内生成新快照并把旧快照移出锁外析构，
 *   彻底杜绝用户回调捕获对象析构重入导致非重入 FRWLock 自死锁；
 * - 每个条目内嵌原子 `bActive` 标志，`Remove` / `Reset` 同步将之置为 false，
 *   确保已在广播快照或派发队列中的回调在 `FObserverSubscription::Reset()` 返回后绝不再执行。
 *
 * @tparam TEntry 条目类型（必须包含 `uint64 SubscriptionId = 0;` 与 `std::atomic<bool> bActive{true};`）
 */
template <typename TEntry>
class TCowListenerList {
public:
    using FEntryPtr = TSharedRef<TEntry, ESPMode::ThreadSafe>;
    using FSnapshotPtr = TSharedPtr<const TArray<FEntryPtr>>;

    TCowListenerList() = default;
    ~TCowListenerList() = default;

    TCowListenerList(const TCowListenerList&) = delete;
    TCowListenerList& operator=(const TCowListenerList&) = delete;
    TCowListenerList(TCowListenerList&&) = delete;
    TCowListenerList& operator=(TCowListenerList&&) = delete;

    /**
     * @brief 追加新订阅条目并原子替换快照（旧快照出锁后析构）
     * @param InEntry 待追加条目（将分配唯一 SubscriptionId）
     * @param OutAddedEntry 可选输出已加入堆槽位的条目共享引用
     * @return 分配的唯一订阅 ID（>= 1）
     */
    uint64 Add(TEntry InEntry, TSharedPtr<TEntry, ESPMode::ThreadSafe>* OutAddedEntry = nullptr) {
        FSnapshotPtr RetiredSnapshot;
        uint64 SubscriptionId = 0;
        {
            FWriteScopeLock WriteLock(Lock);
            SubscriptionId = ++NextId;
            InEntry.SubscriptionId = SubscriptionId;
            const FEntryPtr EntryRef = MakeShared<TEntry, ESPMode::ThreadSafe>(MoveTemp(InEntry));
            if (OutAddedEntry != nullptr) {
                *OutAddedEntry = EntryRef;
            }

            TArray<FEntryPtr> Updated;
            if (Snapshot.IsValid()) {
                Updated.Reserve(Snapshot->Num() + 1);
                Updated.Append(*Snapshot);
            } else {
                Updated.Reserve(1);
            }
            Updated.Add(EntryRef);
            RetiredSnapshot = MoveTemp(Snapshot);
            Snapshot = MakeShared<const TArray<FEntryPtr>>(MoveTemp(Updated));
        }
        return SubscriptionId;
    }

    /**
     * @brief 按订阅 ID 移除条目（先同步置 bActive = false，再替换快照并将旧快照移出锁外析构）
     * @param SubscriptionId 目标订阅 ID
     * @param OutIsEmpty 可选输出移除后列表是否已变空
     * @return 命中并成功移除返回 true
     */
    bool Remove(uint64 SubscriptionId, bool* OutIsEmpty = nullptr) {
        FSnapshotPtr RetiredSnapshot;
        bool bRemoved = false;
        bool bEmptyAfter = false;
        {
            FWriteScopeLock WriteLock(Lock);
            if (!Snapshot.IsValid()) {
                if (OutIsEmpty != nullptr) {
                    *OutIsEmpty = true;
                }
                return false;
            }

            const TArray<FEntryPtr>& Current = *Snapshot;
            int32 TargetIndex = INDEX_NONE;
            for (int32 Index = 0; Index < Current.Num(); ++Index) {
                if (Current[Index]->SubscriptionId == SubscriptionId) {
                    TargetIndex = Index;
                    break;
                }
            }

            if (TargetIndex == INDEX_NONE) {
                if (OutIsEmpty != nullptr) {
                    *OutIsEmpty = Current.IsEmpty();
                }
                return false;
            }

            Current[TargetIndex]->bActive.store(false, std::memory_order_release);
            bRemoved = true;
            RetiredSnapshot = MoveTemp(Snapshot);

            if (Current.Num() == 1) {
                bEmptyAfter = true;
            } else {
                TArray<FEntryPtr> Updated;
                Updated.Reserve(Current.Num() - 1);
                for (int32 Index = 0; Index < Current.Num(); ++Index) {
                    if (Index != TargetIndex) {
                        Updated.Add(Current[Index]);
                    }
                }
                Snapshot = MakeShared<const TArray<FEntryPtr>>(MoveTemp(Updated));
            }
        }
        if (OutIsEmpty != nullptr) {
            *OutIsEmpty = bEmptyAfter;
        }
        return bRemoved;
    }

    /**
     * @brief 按谓词批量清理失效条目（先检查避免无意义写锁分配，移除时置 bActive = false 并出锁析构旧快照）
     * @tparam TPred 谓词类型，接收 const TEntry& 返回 bool
     * @param Pred 满足条件将被移除的谓词
     * @return 被移除的条目数量
     */
    template <typename TPred>
    int32 RemoveIf(TPred&& Pred) {
        {
            FReadScopeLock ReadLock(Lock);
            if (!Snapshot.IsValid()) {
                return 0;
            }
            bool bHasAnyMatch = false;
            for (const FEntryPtr& Entry : *Snapshot) {
                if (Pred(*Entry)) {
                    bHasAnyMatch = true;
                    break;
                }
            }
            if (!bHasAnyMatch) {
                return 0;
            }
        }

        FSnapshotPtr RetiredSnapshot;
        int32 RemovedCount = 0;
        {
            FWriteScopeLock WriteLock(Lock);
            if (!Snapshot.IsValid()) {
                return 0;
            }
            TArray<FEntryPtr> Kept;
            Kept.Reserve(Snapshot->Num());
            for (const FEntryPtr& Entry : *Snapshot) {
                if (Pred(*Entry)) {
                    Entry->bActive.store(false, std::memory_order_release);
                    ++RemovedCount;
                } else {
                    Kept.Add(Entry);
                }
            }
            if (RemovedCount > 0) {
                RetiredSnapshot = MoveTemp(Snapshot);
                if (!Kept.IsEmpty()) {
                    Snapshot = MakeShared<const TArray<FEntryPtr>>(MoveTemp(Kept));
                }
            }
        }
        return RemovedCount;
    }

    /**
     * @brief 清空所有订阅条目（同步置全部 bActive = false 并出锁析构旧快照）
     */
    void Reset() {
        FSnapshotPtr RetiredSnapshot;
        {
            FWriteScopeLock WriteLock(Lock);
            if (Snapshot.IsValid()) {
                for (const FEntryPtr& Entry : *Snapshot) {
                    Entry->bActive.store(false, std::memory_order_release);
                }
                RetiredSnapshot = MoveTemp(Snapshot);
            }
        }
    }

    /**
     * @brief 瞬态读锁抓取当前只读快照指针
     * @return 不可变快照共享指针（为空表示当前无活跃条目）
     */
    [[nodiscard]] FSnapshotPtr GetSnapshot() const {
        FReadScopeLock ReadLock(Lock);
        return Snapshot;
    }

    /**
     * @brief 获取当前条目总数
     * @return 条目总数
     */
    [[nodiscard]] int32 Num() const {
        FReadScopeLock ReadLock(Lock);
        return Snapshot.IsValid() ? Snapshot->Num() : 0;
    }

private:
    mutable FRWLock Lock;
    FSnapshotPtr Snapshot;
    uint64 NextId = 0;
};
