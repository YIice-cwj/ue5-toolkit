/**
 * @file TGameCoroState.h
 * @brief 泛型与 void 特化 C++20 协程共享状态模板定义（支持单锁原子发布、只移动结果与中文状态错误）
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FGameCoroStateBase.h"
#include "Misc/ScopeLock.h"
#include "Types/TGameResult.h"

#include <type_traits>

/**
 * @brief 泛型协程共享状态（承载返回值或取消错误，支持仅移动返回值类型）
 * @tparam T 协程返回值类型
 */
template <typename T>
class TGameCoroState final : public FGameCoroStateBase {
public:
    TGameCoroState() = default;

    /**
     * @brief 在单锁内原子写入协程返回值并切换终态，随后出锁派发完成通知
     * @tparam U 可转换为 T 的值类型
     * @param InValue 返回值
     */
    template <typename U>
    void SetResult(U&& InValue) {
        TArray<FCompletionCallback> LocalCallbacks;
        FCancellationTokenRegistration LocalReg;
        {
            FScopeLock Lock(&StateLock);
            if (bCancelRequested.load(std::memory_order_acquire)
                || Status.load(std::memory_order_acquire) != EGameCoroStatus::Running) {
                return;
            }
            ResultStorage.Emplace(Forward<U>(InValue));
            if (!TransitionToCompletedUnderLock(LocalCallbacks, LocalReg)) {
                return;
            }
        }
        DispatchCompletionOutOfLock(EGameCoroStatus::Completed, MoveTemp(LocalCallbacks), MoveTemp(LocalReg));
    }

    /**
     * @brief 提取当前协程执行结果的拷贝（仅当 T 可拷贝构造时启用）
     * @return 包含返回值或中文错误信息的 TGameResult<T>
     */
    [[nodiscard]] TGameResult<T> GetResult() const
        requires std::is_copy_constructible_v<T> {
        FScopeLock Lock(&StateLock);
        const EGameCoroStatus CurrentStatus = Status.load(std::memory_order_acquire);
        if (CurrentStatus == EGameCoroStatus::Completed && ResultStorage.IsSet()) {
            return TGameResult<T>::Success(ResultStorage.GetValue());
        }
        if (CurrentStatus == EGameCoroStatus::Cancelled || bCancelRequested.load(std::memory_order_acquire)) {
            return TGameResult<T>::Failure(MakeCancelledError());
        }
        return TGameResult<T>::Failure(MakeNotCompletedError());
    }

    /**
     * @brief 以移动语义提取当前协程执行结果（支持 TUniquePtr 等仅移动类型）
     * @return 包含移动后返回值或中文错误信息的 TGameResult<T>
     */
    [[nodiscard]] TGameResult<T> TakeResult() {
        FScopeLock Lock(&StateLock);
        const EGameCoroStatus CurrentStatus = Status.load(std::memory_order_acquire);
        if (CurrentStatus == EGameCoroStatus::Completed && ResultStorage.IsSet()) {
            T MovedValue = MoveTemp(ResultStorage.GetValue());
            ResultStorage.Reset();
            return TGameResult<T>::Success(MoveTemp(MovedValue));
        }
        if (CurrentStatus == EGameCoroStatus::Cancelled || bCancelRequested.load(std::memory_order_acquire)) {
            return TGameResult<T>::Failure(MakeCancelledError());
        }
        return TGameResult<T>::Failure(MakeNotCompletedError());
    }

private:
    TOptional<T> ResultStorage;
};

/**
 * @brief void 特化协程共享状态
 */
template <>
class TGameCoroState<void> final : public FGameCoroStateBase {
public:
    TGameCoroState() = default;

    /**
     * @brief 标记 void 协程正常执行完成并派发通知
     */
    void SetCompleted() {
        if (bCancelRequested.load(std::memory_order_acquire)) {
            return;
        }
        MarkCompletedProtected();
    }

    /**
     * @brief 提取 void 协程的执行状态结果
     * @return 成功完成返回 Success()，已取消或未完成返回对应中文错误
     */
    [[nodiscard]] TGameResult<void> GetResult() const {
        const EGameCoroStatus CurrentStatus = GetStatus();
        if (CurrentStatus == EGameCoroStatus::Completed) {
            return TGameResult<void>::Success();
        }
        if (CurrentStatus == EGameCoroStatus::Cancelled || ShouldAbort()) {
            return TGameResult<void>::Failure(MakeCancelledError());
        }
        return TGameResult<void>::Failure(MakeNotCompletedError());
    }
};
