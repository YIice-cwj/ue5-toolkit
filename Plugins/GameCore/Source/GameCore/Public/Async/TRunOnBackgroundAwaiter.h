/**
 * @file TRunOnBackgroundAwaiter.h
 * @brief 在后台工作线程执行计算并自动切回发起线程交付结果的协程 Awaiter 声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroSuspensionGuard.h"
#include "Templates/Function.h"

namespace Game::Coro::Detail {

/**
 * @brief 统一的后台计算调度与回原线程恢复执行辅助函数
 * @param InGuard 挂起点协程帧安全守卫
 * @param bHopBackToGameThread 完成后是否自动切回 GameThread
 * @param ExecuteWork 后台工作闭包
 */
GAMECORE_API void DispatchBackgroundAwaiterWork(
    TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard,
    bool bHopBackToGameThread,
    TFunction<void()> ExecuteWork
);

/**
 * @brief 记录后台计算传入空闭包时的中文告警日志
 */
GAMECORE_API void LogEmptyBackgroundWorkWarning();

} // namespace Game::Coro::Detail

namespace Game::Coro {

/**
 * @brief 在后台工作线程执行计算闭包并自动切回原线程（若发起自 GameThread 则自动回 GameThread）交付结果的 Awaiter
 * @tparam TResult 后台计算结果类型
 */
template <typename TResult>
class TRunOnBackgroundAwaiter {
public:
    /**
     * @brief 构造后台计算等待器
     * @param InWork 后台执行闭包
     */
    explicit TRunOnBackgroundAwaiter(TFunction<TResult()> InWork)
        : Work(MoveTemp(InWork))
        , bReturnToGameThread(IsInGameThread())
        , ResultSlot(MakeShared<TOptional<TResult>, ESPMode::ThreadSafe>()) {
    }

    /**
     * @brief 始终挂起以投递至后台线程执行
     * @return 恒返回 false
     */
    [[nodiscard]] constexpr bool await_ready() const noexcept {
        return false;
    }

    /**
     * @brief 挂起协程并在后台线程计算完成后按需切回 GameThread 恢复
     * @param InGuard 挂起点协程帧安全守卫
     */
    void SuspendWithGuard(TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard) {
        if (!Work) {
            Detail::LogEmptyBackgroundWorkWarning();
            InGuard->AbortAndDestroyFrame();
            return;
        }
        TSharedRef<TOptional<TResult>, ESPMode::ThreadSafe> CapturedSlot = ResultSlot;
        Detail::DispatchBackgroundAwaiterWork(
            MoveTemp(InGuard),
            bReturnToGameThread,
            [CapturedSlot, BgWork = MoveTemp(Work)]() mutable {
                CapturedSlot->Emplace(BgWork());
            }
        );
    }

    /**
     * @brief 恢复后移动提取后台计算结果
     * @return 计算结果实例
     */
    [[nodiscard]] TResult await_resume() {
        check(ResultSlot->IsSet());
        return MoveTemp(ResultSlot->GetValue());
    }

private:
    TFunction<TResult()> Work;
    bool bReturnToGameThread = true;
    TSharedRef<TOptional<TResult>, ESPMode::ThreadSafe> ResultSlot;
};

/**
 * @brief 在后台工作线程执行无返回值闭包并自动切回原线程恢复执行的 Awaiter 特化
 */
template <>
class TRunOnBackgroundAwaiter<void> {
public:
    /**
     * @brief 构造无返回值后台计算等待器
     * @param InWork 后台执行闭包
     */
    explicit TRunOnBackgroundAwaiter(TFunction<void()> InWork)
        : Work(MoveTemp(InWork))
        , bReturnToGameThread(IsInGameThread()) {
    }

    /**
     * @brief 始终挂起以投递至后台线程执行
     * @return 恒返回 false
     */
    [[nodiscard]] constexpr bool await_ready() const noexcept {
        return false;
    }

    /**
     * @brief 挂起协程并在后台任务完成后按需切回 GameThread 恢复
     * @param InGuard 挂起点协程帧安全守卫
     */
    void SuspendWithGuard(TSharedRef<FGameCoroSuspensionGuard, ESPMode::ThreadSafe> InGuard) {
        if (!Work) {
            Detail::LogEmptyBackgroundWorkWarning();
            InGuard->AbortAndDestroyFrame();
            return;
        }
        Detail::DispatchBackgroundAwaiterWork(MoveTemp(InGuard), bReturnToGameThread, MoveTemp(Work));
    }

    /**
     * @brief 恢复执行空操作
     */
    constexpr void await_resume() const noexcept {
    }

private:
    TFunction<void()> Work;
    bool bReturnToGameThread = true;
};

/**
 * @brief 在后台工作线程执行带返回值闭包并在完成后自动切回发起线程交付结果
 * @tparam TResult 闭包返回值类型
 * @param InWork 后台计算闭包
 * @return 后台计算 Awaiter
 */
template <typename TResult>
[[nodiscard]] TRunOnBackgroundAwaiter<TResult> RunOnBackground(TFunction<TResult()> InWork) {
    return TRunOnBackgroundAwaiter<TResult>(MoveTemp(InWork));
}

} // namespace Game::Coro
