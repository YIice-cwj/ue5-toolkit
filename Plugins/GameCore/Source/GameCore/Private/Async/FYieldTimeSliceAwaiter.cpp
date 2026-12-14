/**
 * @file FYieldTimeSliceAwaiter.cpp
 * @brief 基于 FTimeSliceScheduler 的帧预算时间切片让出等待原语实现
 */

#include "Async/FYieldTimeSliceAwaiter.h"

#include "Async/FGameCoroStateBase.h"
#include "Async/FTimeSliceScheduler.h"
#include "Async/UTimeSlicedTaskSubsystem.h"
#include "Logging/GameCoreLog.h"

namespace Game::Coro {

/**
 * @brief 构造绑定时间切片调度器的让出等待器
 * @param InScheduler 时间切片调度器指针
 */
FYieldTimeSliceAwaiter::FYieldTimeSliceAwaiter(FTimeSliceScheduler* InScheduler) noexcept
    : Scheduler(InScheduler) {
}

/**
 * @brief 将协程单步恢复任务压入 FTimeSliceScheduler
 * @param InGuard 挂起点协程帧安全守卫
 */
void FYieldTimeSliceAwaiter::SuspendWithGuard(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard
) {
    if (Scheduler == nullptr) {
        GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】YieldTimeSlice 挂起失败：时间切片调度器为空。"));
        InGuard->AbortAndDestroyFrame();
        return;
    }

    const uint64 TaskId = Scheduler->EnqueueTask(
        [InGuard]() {
            return !InGuard->IsHandled() && !InGuard->GetState()->ShouldAbort();
        },
        [InGuard]() {
            InGuard->ResumeOrAbort();
            return false;
        }
    );

    if (TaskId == 0ULL) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】YieldTimeSlice 挂起前协程已被取消或宿主已失效，取消入队。"));
        InGuard->AbortAndDestroyFrame();
    }
}

/**
 * @brief 基于世界上下文绑定的 UTimeSlicedTaskSubsystem 让出当前时间切片
 * @param WorldContextObject 世界上下文对象
 * @return 时间切片让出 Awaiter
 */
FYieldTimeSliceAwaiter YieldTimeSlice(const UObject* WorldContextObject) noexcept {
    UTimeSlicedTaskSubsystem* Subsystem = UTimeSlicedTaskSubsystem::GetPtr(WorldContextObject);
    return FYieldTimeSliceAwaiter(Subsystem ? &Subsystem->GetScheduler() : nullptr);
}

} // namespace Game::Coro
