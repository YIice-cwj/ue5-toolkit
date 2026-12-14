/**
 * @file FThrottledTickScheduler.cpp
 * @brief 纯 C++ 分级交错节流心跳调度器实现
 */

#include "Async/FThrottledTickScheduler.h"
#include "Logging/GameCoreLog.h"

/**
 * @brief 推进调度器中心跳时间
 * @param DeltaTime 帧流逝时间
 */
void FThrottledTickScheduler::Tick(float DeltaTime) {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::Tick 必须在 GameThread 调用"));

    if ((Entries.IsEmpty() && PendingAdditions.IsEmpty()) || bIsIterating) {
        return;
    }

    bIsIterating = true;
    const int32 InitialCount = Entries.Num();
    for (int32 Index = 0; Index < InitialCount && Index < Entries.Num(); ++Index) {
        TickSingleEntry(Entries[Index], DeltaTime);
    }
    bIsIterating = false;

    TArray<FThrottledEntry> RetiredEntries;
    for (FThrottledEntry& Entry : Entries) {
        if (Entry.bPendingRemoval) {
            RetiredEntries.Add(MoveTemp(Entry));
        }
    }
    if (!RetiredEntries.IsEmpty()) {
        Entries.RemoveAllSwap([](const FThrottledEntry& E) {
            return E.bPendingRemoval;
        }, EAllowShrinking::No);
    }

    if (!PendingAdditions.IsEmpty()) {
        Entries.Append(MoveTemp(PendingAdditions));
        PendingAdditions.Reset();
    }
}

/**
 * @brief 注册无宿主绑定的全局节流心跳
 * @param IntervalSeconds 间隔秒数
 * @param Callback 心跳回调闭包
 * @return 分配的句柄 ID
 */
uint64 FThrottledTickScheduler::RegisterIntervalTick(
    float IntervalSeconds,
    FThrottledTickCallback Callback) {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::RegisterIntervalTick 必须在 GameThread 调用"));
    return RegisterIntervalTick(FOwnerValidator(nullptr), IntervalSeconds, MoveTemp(Callback));
}

/**
 * @brief 注册自定义秒级间隔节流心跳（通用校验器闭包）
 * @param InValidator 宿主生命周期有效性校验器
 * @param IntervalSeconds 间隔秒数
 * @param Callback 心跳回调闭包
 * @return 分配的句柄 ID
 */
uint64 FThrottledTickScheduler::RegisterIntervalTick(
    FOwnerValidator InValidator,
    float IntervalSeconds,
    FThrottledTickCallback Callback) {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::RegisterIntervalTick 必须在 GameThread 调用"));

    if (!Callback) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】注册节流心跳失败：回调闭包为空。"));
        return 0ULL;
    }
    if (InValidator && !InValidator()) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】跳过注册节流心跳：宿主校验器已失效。"));
        return 0ULL;
    }

    const uint64 AllocatedId = NextHandleId++;
    FThrottledEntry NewEntry;
    NewEntry.HandleId = AllocatedId;
    NewEntry.OwnerValidator = MoveTemp(InValidator);
    NewEntry.Callback = MoveTemp(Callback);
    NewEntry.Interval = IntervalSeconds > 0.0f ? IntervalSeconds : 0.0f;
    NewEntry.CallbackElapsed = 0.0f;
    NewEntry.bPendingRemoval = false;

    if (NewEntry.Interval > 0.0f) {
        NewEntry.StaggerAccumulator = static_cast<float>(AllocatedId % 8ULL) * (NewEntry.Interval / 8.0f);
    } else {
        NewEntry.StaggerAccumulator = 0.0f;
    }

    if (bIsIterating) {
        PendingAdditions.Add(MoveTemp(NewEntry));
    } else {
        Entries.Add(MoveTemp(NewEntry));
    }
    return AllocatedId;
}

/**
 * @brief 针对 UE5 UObject 弱引用的重载注册接口
 * @param Owner 宿主对象弱引用
 * @param IntervalSeconds 间隔秒数
 * @param Callback 心跳回调闭包
 * @return 分配的句柄 ID
 */
uint64 FThrottledTickScheduler::RegisterIntervalTick(
    TWeakObjectPtr<UObject> Owner,
    float IntervalSeconds,
    FThrottledTickCallback Callback) {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::RegisterIntervalTick 必须在 GameThread 调用"));

    if (!Callback) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】注册节流心跳失败：回调闭包为空。"));
        return 0ULL;
    }
    if (!Owner.IsValid()) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】跳过注册节流心跳：宿主 UObject 为空或已失效。"));
        return 0ULL;
    }
    return RegisterIntervalTick(
        FOwnerValidator([Owner]() -> bool {
            return Owner.IsValid();
        }),
        IntervalSeconds,
        MoveTemp(Callback)
    );
}

/**
 * @brief 依句柄 ID 注销心跳任务
 * @param HandleId 目标句柄 ID
 * @return 存在有效任务并成功标记注销返回 true
 */
bool FThrottledTickScheduler::UnregisterTick(uint64 HandleId) {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::UnregisterTick 必须在 GameThread 调用"));

    if (HandleId == 0ULL) {
        return false;
    }

    FThrottledEntry RetiredEntry;
    for (int32 Index = 0; Index < Entries.Num(); ++Index) {
        if (Entries[Index].HandleId == HandleId && !Entries[Index].bPendingRemoval) {
            if (bIsIterating) {
                Entries[Index].bPendingRemoval = true;
            } else {
                RetiredEntry = MoveTemp(Entries[Index]);
                Entries.RemoveAtSwap(Index, EAllowShrinking::No);
            }
            return true;
        }
    }

    for (int32 Index = 0; Index < PendingAdditions.Num(); ++Index) {
        if (PendingAdditions[Index].HandleId == HandleId) {
            RetiredEntry = MoveTemp(PendingAdditions[Index]);
            PendingAdditions.RemoveAtSwap(Index, EAllowShrinking::No);
            return true;
        }
    }

    return false;
}

/**
 * @brief 动态调整指定任务的间隔秒数
 * @param HandleId 目标句柄 ID
 * @param NewIntervalSeconds 新间隔秒数
 * @return 调整成功返回 true
 */
bool FThrottledTickScheduler::SetTickInterval(uint64 HandleId, float NewIntervalSeconds) {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::SetTickInterval 必须在 GameThread 调用"));

    if (HandleId == 0ULL) {
        return false;
    }

    const float NormalizedInterval = NewIntervalSeconds > 0.0f ? NewIntervalSeconds : 0.0f;
    for (FThrottledEntry& Entry : Entries) {
        if (Entry.HandleId == HandleId && !Entry.bPendingRemoval) {
            ApplyIntervalToEntry(Entry, NormalizedInterval);
            return true;
        }
    }
    for (FThrottledEntry& Entry : PendingAdditions) {
        if (Entry.HandleId == HandleId && !Entry.bPendingRemoval) {
            ApplyIntervalToEntry(Entry, NormalizedInterval);
            return true;
        }
    }
    return false;
}

/**
 * @brief 查询目标任务是否处于活跃注册态
 * @param HandleId 目标句柄 ID
 * @return 活跃态返回 true
 */
bool FThrottledTickScheduler::IsTickActive(uint64 HandleId) const {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::IsTickActive 必须在 GameThread 调用"));

    if (HandleId == 0ULL) {
        return false;
    }

    for (const FThrottledEntry& Entry : Entries) {
        if (Entry.HandleId == HandleId && !Entry.bPendingRemoval) {
            return !Entry.OwnerValidator || Entry.OwnerValidator();
        }
    }

    for (const FThrottledEntry& Entry : PendingAdditions) {
        if (Entry.HandleId == HandleId && !Entry.bPendingRemoval) {
            return !Entry.OwnerValidator || Entry.OwnerValidator();
        }
    }

    return false;
}

/**
 * @brief 查询当前已注册的心跳任务总数
 * @return 任务总数
 */
int32 FThrottledTickScheduler::GetRegisteredCount() const {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::GetRegisteredCount 必须在 GameThread 调用"));

    int32 ActiveCount = 0;
    for (const FThrottledEntry& Entry : Entries) {
        if (!Entry.bPendingRemoval) {
            ++ActiveCount;
        }
    }
    for (const FThrottledEntry& Entry : PendingAdditions) {
        if (!Entry.bPendingRemoval) {
            ++ActiveCount;
        }
    }
    return ActiveCount;
}

/**
 * @brief 清空全部已注册心跳任务
 */
void FThrottledTickScheduler::ClearAll() {
    checkf(IsInGameThread(), TEXT("【Async】FThrottledTickScheduler::ClearAll 必须在 GameThread 调用"));

    TArray<FThrottledEntry> RetiredPending = MoveTemp(PendingAdditions);
    PendingAdditions.Reset();
    if (bIsIterating) {
        for (FThrottledEntry& Entry : Entries) {
            Entry.bPendingRemoval = true;
        }
        return;
    }
    TArray<FThrottledEntry> RetiredEntries = MoveTemp(Entries);
    Entries.Reset();
}

/**
 * @brief 查询是否无活跃任务（同时检查活跃队列与重入待追加队列，忽略已标记待移除项）
 * @return 为空返回 true
 */
bool FThrottledTickScheduler::IsEmpty() const noexcept {
    for (const FThrottledEntry& Entry : Entries) {
        if (!Entry.bPendingRemoval) {
            return false;
        }
    }
    for (const FThrottledEntry& Entry : PendingAdditions) {
        if (!Entry.bPendingRemoval) {
            return false;
        }
    }
    return true;
}

/**
 * @brief 将预定义频率枚举转换为秒数间隔
 * @param Rate 预定义频率枚举
 * @return 对应秒数
 */
float FThrottledTickScheduler::RateToIntervalSeconds(EThrottledRate Rate) {
    switch (Rate) {
        case EThrottledRate::EveryFrame:
            return 0.0f;
        case EThrottledRate::Rate30Hz:
            return 1.0f / 30.0f;
        case EThrottledRate::Rate10Hz:
            return 0.1f;
        case EThrottledRate::Rate2Hz:
            return 0.5f;
        case EThrottledRate::Rate1Hz:
            return 1.0f;
        default:
            GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】未知 EThrottledRate 枚举值 %u，回退为 EveryFrame。"), static_cast<uint32>(Rate));
            return 0.0f;
    }
}

/**
 * @brief 推进单条心跳任务并在到期时触发回调
 * @param Entry 目标心跳条目
 * @param DeltaTime 当前帧流逝时间
 */
void FThrottledTickScheduler::TickSingleEntry(FThrottledEntry& Entry, float DeltaTime) {
    if (Entry.bPendingRemoval) {
        return;
    }

    if (Entry.OwnerValidator && !Entry.OwnerValidator()) {
        Entry.bPendingRemoval = true;
        return;
    }

    if (Entry.Interval <= 0.0f) {
        Entry.Callback(DeltaTime);
        if (!Entry.bPendingRemoval && Entry.OwnerValidator && !Entry.OwnerValidator()) {
            Entry.bPendingRemoval = true;
        }
        return;
    }

    Entry.StaggerAccumulator += DeltaTime;
    Entry.CallbackElapsed += DeltaTime;
    if (Entry.StaggerAccumulator >= Entry.Interval) {
        const float ActualElapsed = Entry.CallbackElapsed;
        Entry.CallbackElapsed = 0.0f;
        Entry.StaggerAccumulator = FMath::Fmod(Entry.StaggerAccumulator, Entry.Interval);
        Entry.Callback(ActualElapsed);
        if (!Entry.bPendingRemoval && Entry.OwnerValidator && !Entry.OwnerValidator()) {
            Entry.bPendingRemoval = true;
        }
    }
}

/**
 * @brief 更新单个条目的触发间隔并钳制当前累计时长
 * @param Entry 目标心跳条目
 * @param NormalizedInterval 归一化后的非负间隔秒数
 */
void FThrottledTickScheduler::ApplyIntervalToEntry(FThrottledEntry& Entry, float NormalizedInterval) noexcept {
    if (FMath::Abs(Entry.Interval - NormalizedInterval) <= KINDA_SMALL_NUMBER) {
        return;
    }
    Entry.Interval = NormalizedInterval;
    if (NormalizedInterval <= 0.0f) {
        Entry.StaggerAccumulator = 0.0f;
        Entry.CallbackElapsed = 0.0f;
    } else if (Entry.StaggerAccumulator >= NormalizedInterval) {
        Entry.StaggerAccumulator = NormalizedInterval;
    }
}
