/**
 * @file FGameThreadTaskRunner.cpp
 * @brief 后台任务与回主线程续体统一执行工具实现
 */

#include "Async/FGameThreadTaskRunner.h"

#include "Async/Async.h"
#include "Async/TaskGraphInterfaces.h"
#include "HAL/CriticalSection.h"
#include "HAL/Event.h"
#include "HAL/PlatformTime.h"
#include "Logging/GameCoreLog.h"
#include "Misc/ScopeLock.h"

#include <atomic>

namespace {

std::atomic<int32> GInFlightBackgroundTasks{0};
std::atomic<int32> GActiveFlushWaiters{0};
std::atomic<uint64> GTaskCancelEpoch{1ULL};
thread_local uint64 GCurrentTaskDispatchEpoch = 0ULL;
FCriticalSection GActiveTasksLock;
TArray<UE::Tasks::FTask> GActiveTasks;
FCriticalSection GFlushWakeLock;
TArray<FEvent*> GFlushWakeEvents;

/**
 * @brief 后台任务执行期间将当前线程绑定至派发取消世代的 RAII 守卫
 */
struct FScopedTaskDispatchEpoch {
    explicit FScopedTaskDispatchEpoch(uint64 InEpoch) noexcept
        : PreviousEpoch(GCurrentTaskDispatchEpoch) {
        GCurrentTaskDispatchEpoch = InEpoch;
    }

    ~FScopedTaskDispatchEpoch() noexcept {
        GCurrentTaskDispatchEpoch = PreviousEpoch;
    }

    FScopedTaskDispatchEpoch(const FScopedTaskDispatchEpoch&) = delete;
    FScopedTaskDispatchEpoch& operator=(const FScopedTaskDispatchEpoch&) = delete;

    uint64 PreviousEpoch = 0ULL;
};

/**
 * @brief 唤醒所有正在排空等待中的 FlushInFlightTasks 调用方
 */
void NotifyFlushWaiters() noexcept {
    FScopeLock Lock(&GFlushWakeLock);
    for (FEvent* WakeEvent : GFlushWakeEvents) {
        if (WakeEvent != nullptr) {
            WakeEvent->Trigger();
        }
    }
}

/**
 * @brief 仅当存在活跃排空等待者时触发唤醒（常态热路径零锁开销）
 */
void NotifyFlushWaitersIfActive() noexcept {
    if (GActiveFlushWaiters.load(std::memory_order_seq_cst) > 0) {
        NotifyFlushWaiters();
    }
}

/**
 * @brief 按调用线程安全语义校验宿主弱引用有效性（主线程走 IsValid 严格拦截待回收对象，后台线程走 IsValid(false, true)）
 * @param Owner 宿主对象弱引用
 * @return 宿主仍存活有效返回 true
 */
bool IsOwnerValidForThread(const TWeakObjectPtr<UObject>& Owner) noexcept {
    return IsInGameThread() ? Owner.IsValid() : Owner.IsValid(false, true);
}

/**
 * @brief 在持有 GActiveTasksLock 的前提下移除所有已完成的底层任务句柄
 */
void PruneCompletedActiveTasksLocked() {
    GActiveTasks.RemoveAllSwap([](const UE::Tasks::FTask& Existing) {
        return Existing.IsCompleted();
    }, EAllowShrinking::No);
}

/**
 * @brief 清理任务追踪表中已完成的底层任务句柄
 */
void PruneCompletedActiveTasks() {
    FScopeLock Lock(&GActiveTasksLock);
    PruneCompletedActiveTasksLocked();
}

/**
 * @brief 在指定截止时间内等待单个已追踪后台任务完成收尾
 * @param Task 目标任务句柄
 * @param DeadlineSeconds 绝对截止时间戳
 * @param bOnGameThread 当前是否在 GameThread 上等待
 * @return 任务顺利完成返回 true，超时返回 false
 */
bool WaitSingleTrackedTask(const UE::Tasks::FTask& Task, double DeadlineSeconds, bool bOnGameThread) {
    while (Task.IsValid() && !Task.IsCompleted()) {
        const double RemainingSeconds = DeadlineSeconds - FPlatformTime::Seconds();
        if (RemainingSeconds <= 0.0) {
            return false;
        }
        if (bOnGameThread) {
            FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            if (!Task.IsCompleted()) {
                const double StepWaitMs = FMath::Min(5.0, RemainingSeconds * 1000.0);
                Task.Wait(FTimespan::FromMilliseconds(StepWaitMs));
            }
        } else if (!Task.Wait(FTimespan::FromSeconds(RemainingSeconds))) {
            return false;
        }
    }
    return true;
}

/**
 * @brief 等待已登记的活跃任务句柄彻底完成收尾
 * @param DeadlineSeconds 绝对截止时间戳
 * @return 所有已登记任务在截止时间前均已完成返回 true
 */
bool WaitTrackedTasksUntilCompleted(double DeadlineSeconds) {
    TArray<UE::Tasks::FTask> Snapshot;
    {
        FScopeLock Lock(&GActiveTasksLock);
        PruneCompletedActiveTasksLocked();
        Snapshot = GActiveTasks;
    }

    const bool bOnGameThread = IsInGameThread();
    for (const UE::Tasks::FTask& Task : Snapshot) {
        if (!Task.IsValid() || Task.IsCompleted()) {
            continue;
        }
        if (!WaitSingleTrackedTask(Task, DeadlineSeconds, bOnGameThread)) {
            return false;
        }
    }

    PruneCompletedActiveTasks();
    return true;
}

/**
 * @brief FlushInFlightTasks 栈局部唤醒事件注册 RAII 守卫，保证析构前安全注销
 */
struct FScopedFlushWaiter {
    /**
     * @brief 注册局部唤醒事件并递增活跃排空等待者计数
     * @param InWakeEvent 栈局部自动复位同步事件指针
     */
    explicit FScopedFlushWaiter(FEvent* InWakeEvent) noexcept
        : WakeEvent(InWakeEvent) {
        FScopeLock Lock(&GFlushWakeLock);
        GFlushWakeEvents.Add(WakeEvent);
        GActiveFlushWaiters.fetch_add(1, std::memory_order_seq_cst);
    }

    /**
     * @brief 从唤醒表中注销事件并递减活跃排空等待者计数
     */
    ~FScopedFlushWaiter() noexcept {
        FScopeLock Lock(&GFlushWakeLock);
        GFlushWakeEvents.RemoveSingleSwap(WakeEvent, EAllowShrinking::No);
        GActiveFlushWaiters.fetch_sub(1, std::memory_order_seq_cst);
    }

    FScopedFlushWaiter(const FScopedFlushWaiter&) = delete;
    FScopedFlushWaiter& operator=(const FScopedFlushWaiter&) = delete;

    FEvent* WakeEvent = nullptr;
};

/**
 * @brief 在飞任务计数 RAII 守卫
 */
struct FScopedInFlightTaskTracker {
    FScopedInFlightTaskTracker() noexcept = default;

    ~FScopedInFlightTaskTracker() noexcept {
        if (GInFlightBackgroundTasks.fetch_sub(1, std::memory_order_seq_cst) == 1) {
            NotifyFlushWaitersIfActive();
        }
    }

    FScopedInFlightTaskTracker(const FScopedInFlightTaskTracker&) = delete;
    FScopedInFlightTaskTracker& operator=(const FScopedInFlightTaskTracker&) = delete;
};

/**
 * @brief 注册底层任务句柄并顺带清理已完成的历史句柄
 * @param InTask 新派发的底层任务句柄
 */
void TrackActiveTask(const UE::Tasks::FTask& InTask) {
    FScopeLock Lock(&GActiveTasksLock);
    PruneCompletedActiveTasksLocked();
    GActiveTasks.Add(InTask);
}

/**
 * @brief 统一派发受在飞追踪、取消世代、协同令牌与可选宿主守卫保护的后台任务
 * @param bHasOwner 是否启用宿主 UObject 存活守卫
 * @param Owner 宿主对象弱引用
 * @param CancellationToken 外部协同取消令牌
 * @param BackgroundWork 后台工作体闭包
 * @return 异步任务控制句柄
 */
FGameAsyncTaskHandle LaunchTrackedBackgroundTask(
    bool bHasOwner,
    TWeakObjectPtr<UObject> Owner,
    FCancellationToken CancellationToken,
    TFunction<void()> BackgroundWork
) {
    if (!BackgroundWork) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】FGameThreadTaskRunner::Run 失败：后台工作闭包为空。"));
        return FGameAsyncTaskHandle();
    }
    if (CancellationToken.IsCancellationRequested() || (bHasOwner && !IsOwnerValidForThread(Owner))) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】跳过 FGameThreadTaskRunner::Run：令牌已取消或宿主已失效。"));
        return FGameAsyncTaskHandle();
    }

    const uint64 DispatchEpoch = GTaskCancelEpoch.load(std::memory_order_acquire);
    TSharedPtr<std::atomic<bool>, ESPMode::ThreadSafe> TaskCancelFlag = MakeShared<std::atomic<bool>, ESPMode::ThreadSafe>(false);
    GInFlightBackgroundTasks.fetch_add(1, std::memory_order_seq_cst);

    UE::Tasks::FTask LaunchedTask = UE::Tasks::Launch(
        UE_SOURCE_LOCATION,
        [bHasOwner, Owner, DispatchEpoch, TaskCancelFlag, Token = MoveTemp(CancellationToken), Work = MoveTemp(BackgroundWork)]() mutable {
            const FScopedInFlightTaskTracker Tracker;
            const FScopedTaskDispatchEpoch EpochScope(DispatchEpoch);
            if (GTaskCancelEpoch.load(std::memory_order_acquire) != DispatchEpoch) {
                return;
            }
            if (TaskCancelFlag->load(std::memory_order_acquire) || Token.IsCancellationRequested()) {
                return;
            }
            if (bHasOwner && !IsOwnerValidForThread(Owner)) {
                return;
            }
            Work();
        }
    );

    TrackActiveTask(LaunchedTask);
    GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】FGameThreadTaskRunner 已派发后台任务（Epoch: %llu）。"), DispatchEpoch);
    return FGameAsyncTaskHandle(MoveTemp(LaunchedTask), MoveTemp(TaskCancelFlag));
}

/**
 * @brief 统一投递受可选宿主守卫、协同取消令牌与取消世代保护的主线程续体
 * @param bHasOwner 是否启用宿主存活校验
 * @param Owner 宿主弱引用
 * @param CancellationToken 外部协同取消令牌
 * @param GameThreadWork 主线程工作体闭包
 */
void ScheduleGameThreadWork(
    bool bHasOwner,
    TWeakObjectPtr<UObject> Owner,
    FCancellationToken CancellationToken,
    TFunction<void()> GameThreadWork
) {
    if (!GameThreadWork) {
        return;
    }
    if (CancellationToken.IsCancellationRequested() || (bHasOwner && !IsOwnerValidForThread(Owner))) {
        return;
    }
    const uint64 CurrentEpoch = GTaskCancelEpoch.load(std::memory_order_acquire);
    const uint64 EffectiveEpoch = (GCurrentTaskDispatchEpoch != 0ULL) ? GCurrentTaskDispatchEpoch : CurrentEpoch;
    if (EffectiveEpoch != CurrentEpoch) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】跳过主线程续体投递：后台任务取消世代 (%llu) 已过期 (当前 %llu)。"), EffectiveEpoch, CurrentEpoch);
        return;
    }
    AsyncTask(
        ENamedThreads::GameThread,
        [bHasOwner, Owner, EffectiveEpoch, Token = MoveTemp(CancellationToken), Work = MoveTemp(GameThreadWork)]() {
            if (GTaskCancelEpoch.load(std::memory_order_acquire) != EffectiveEpoch) {
                return;
            }
            if (Token.IsCancellationRequested()) {
                return;
            }
            if (bHasOwner && !Owner.IsValid()) {
                return;
            }
            Work();
        }
    );
    NotifyFlushWaitersIfActive();
}

} // namespace

/**
 * @brief 派发后台任务（工作线程执行，自动追踪在飞计数，工作线程启动时再次校验宿主存活）
 * @param Owner 宿主弱引用（已失效则提前短路不派发）
 * @param BackgroundWork 后台工作体（工作线程执行，禁止触碰 UObject）
 * @return 异步任务控制句柄
 */
FGameAsyncTaskHandle FGameThreadTaskRunner::Run(TWeakObjectPtr<UObject> Owner, TFunction<void()> BackgroundWork) {
    return Run(MoveTemp(Owner), FCancellationToken::None(), MoveTemp(BackgroundWork));
}

/**
 * @brief 派发支持协同取消令牌的后台任务（工作线程启动前自动进行线程安全的宿主存活校验与取消世代校验）
 * @param Owner 宿主弱引用（已失效则提前短路不派发）
 * @param CancellationToken 协同取消令牌（已取消则提前短路不执行）
 * @param BackgroundWork 后台工作体
 * @return 异步任务控制句柄
 */
FGameAsyncTaskHandle FGameThreadTaskRunner::Run(
    TWeakObjectPtr<UObject> Owner,
    FCancellationToken CancellationToken,
    TFunction<void()> BackgroundWork
) {
    return LaunchTrackedBackgroundTask(true, MoveTemp(Owner), MoveTemp(CancellationToken), MoveTemp(BackgroundWork));
}

/**
 * @brief 派发无特定 UObject 宿主绑定的全局后台任务（支持协同取消令牌与在飞计数追踪）
 * @param CancellationToken 协同取消令牌
 * @param BackgroundWork 后台工作体（工作线程执行，禁止触碰 UObject）
 * @return 异步任务控制句柄
 */
FGameAsyncTaskHandle FGameThreadTaskRunner::Run(
    FCancellationToken CancellationToken,
    TFunction<void()> BackgroundWork
) {
    return LaunchTrackedBackgroundTask(false, TWeakObjectPtr<UObject>(), MoveTemp(CancellationToken), MoveTemp(BackgroundWork));
}

/**
 * @brief 回主线程执行续体（宿主失效时静默丢弃，续体内解引用宿主安全）
 * @param Owner 宿主弱引用
 * @param GameThreadWork 续体（GameThread 执行，可安全操作 UObject）
 */
void FGameThreadTaskRunner::RunOnGameThread(TWeakObjectPtr<UObject> Owner, TFunction<void()> GameThreadWork) {
    ScheduleGameThreadWork(true, MoveTemp(Owner), FCancellationToken::None(), MoveTemp(GameThreadWork));
}

/**
 * @brief 回主线程执行支持协同取消令牌的续体（宿主或取消令牌任一失效时静默丢弃）
 * @param Owner 宿主弱引用
 * @param CancellationToken 协同取消令牌
 * @param GameThreadWork 续体（GameThread 执行，可安全操作 UObject）
 */
void FGameThreadTaskRunner::RunOnGameThread(
    TWeakObjectPtr<UObject> Owner,
    FCancellationToken CancellationToken,
    TFunction<void()> GameThreadWork
) {
    ScheduleGameThreadWork(true, MoveTemp(Owner), MoveTemp(CancellationToken), MoveTemp(GameThreadWork));
}

/**
 * @brief 投递无特定 UObject 宿主绑定的全局续体至主线程执行（受全局取消世代保护）
 * @param GameThreadWork 主线程工作体
 */
void FGameThreadTaskRunner::RunOnGameThread(TFunction<void()> GameThreadWork) {
    ScheduleGameThreadWork(false, TWeakObjectPtr<UObject>(), FCancellationToken::None(), MoveTemp(GameThreadWork));
}

/**
 * @brief 投递无特定 UObject 宿主绑定的全局续体至主线程执行（受协同取消令牌与全局取消世代双重保护）
 * @param CancellationToken 协同取消令牌
 * @param GameThreadWork 主线程工作体
 */
void FGameThreadTaskRunner::RunOnGameThread(
    FCancellationToken CancellationToken,
    TFunction<void()> GameThreadWork
) {
    ScheduleGameThreadWork(false, TWeakObjectPtr<UObject>(), MoveTemp(CancellationToken), MoveTemp(GameThreadWork));
}

/**
 * @brief 请求全局取消所有已排队但尚未开始执行（或正在等待投递回主线程）的后台任务
 */
void FGameThreadTaskRunner::CancelAllPendingTasks() noexcept {
    const uint64 NewEpoch = GTaskCancelEpoch.fetch_add(1ULL, std::memory_order_acq_rel) + 1ULL;
    GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】CancelAllPendingTasks 已递增取消世代至 %llu。"), NewEpoch);
}

/**
 * @brief 查询当前正在后台工作线程中执行的在飞任务数量
 * @return 在飞后台任务计数
 */
int32 FGameThreadTaskRunner::GetInFlightTaskCount() noexcept {
    return GInFlightBackgroundTasks.load(std::memory_order_seq_cst);
}

/**
 * @brief 等待所有已派发的后台在飞任务执行完毕（事件驱动零休眠等待并按需泵送主线程续体队列，供模块关停或单元测试排空使用）
 * @param TimeoutSeconds 最大等待超时秒数
 * @return 超时前全部在飞任务排空返回 true
 */
bool FGameThreadTaskRunner::FlushInFlightTasks(double TimeoutSeconds) {
    const double ClampedTimeout = FMath::Max(0.0, TimeoutSeconds);
    const double Deadline = FPlatformTime::Seconds() + ClampedTimeout;
    const bool bOnGameThread = IsInGameThread();

    if (GInFlightBackgroundTasks.load(std::memory_order_seq_cst) > 0) {
        FEventRef WakeEvent(EEventMode::AutoReset);
        const FScopedFlushWaiter WaiterGuard(WakeEvent.Get());

        while (GInFlightBackgroundTasks.load(std::memory_order_seq_cst) > 0) {
            if (bOnGameThread) {
                FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            }

            if (GInFlightBackgroundTasks.load(std::memory_order_seq_cst) == 0) {
                break;
            }

            const double RemainingSeconds = Deadline - FPlatformTime::Seconds();
            if (RemainingSeconds <= 0.0) {
                GAMECORE_LOG(
                    LogGameCoreAsync,
                    Warning,
                    TEXT("【Async】FlushInFlightTasks 超时（%.3f s），仍有 %d 个后台任务处于在飞状态。"),
                    ClampedTimeout,
                    GInFlightBackgroundTasks.load(std::memory_order_seq_cst)
                );
                return false;
            }

            const double MaxWaitMs = bOnGameThread ? 5.0 : static_cast<double>(MAX_uint32 - 1);
            const uint32 WaitMs = static_cast<uint32>(FMath::Clamp(
                FMath::CeilToDouble(RemainingSeconds * 1000.0),
                1.0,
                MaxWaitMs
            ));
            WakeEvent->Wait(WaitMs);
        }
    }

    const bool bTasksCompleted = WaitTrackedTasksUntilCompleted(Deadline);
    if (!bTasksCompleted) {
        GAMECORE_LOG(
            LogGameCoreAsync,
            Warning,
            TEXT("【Async】FlushInFlightTasks 等待底层任务句柄彻底完成收尾超时（%.3f s）。"),
            ClampedTimeout
        );
        return false;
    }

    if (bOnGameThread) {
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
    }

    return true;
}

/**
 * @brief 模块关停阶段显式注销全局活跃任务追踪句柄表并递增取消世代，防止关停期残留句柄引用
 */
void FGameThreadTaskRunner::Shutdown() {
    CancelAllPendingTasks();
    TArray<UE::Tasks::FTask> RetiredTasks;
    {
        FScopeLock Lock(&GActiveTasksLock);
        RetiredTasks = MoveTemp(GActiveTasks);
        GActiveTasks.Reset();
    }
    GAMECORE_LOG(
        LogGameCoreAsync,
        Verbose,
        TEXT("【Async】FGameThreadTaskRunner::Shutdown 已完成关停清理（清理追踪句柄数: %d）。"),
        RetiredTasks.Num()
    );
}
