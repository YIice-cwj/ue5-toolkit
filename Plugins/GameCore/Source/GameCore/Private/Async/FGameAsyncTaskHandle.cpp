/**
 * @file FGameAsyncTaskHandle.cpp
 * @brief 后台异步任务控制句柄实现
 */

#include "Async/FGameAsyncTaskHandle.h"

#include "Logging/GameCoreLog.h"

/**
 * @brief 构造绑定底层任务与轻量原子取消标志的异步任务句柄
 * @param InTask 底层 UE Tasks 句柄
 * @param InCancelFlag 任务级原子取消标志
 */
FGameAsyncTaskHandle::FGameAsyncTaskHandle(
    UE::Tasks::FTask InTask,
    TSharedPtr<std::atomic<bool>, ESPMode::ThreadSafe> InCancelFlag
) noexcept
    : Task(MoveTemp(InTask))
    , CancelFlag(MoveTemp(InCancelFlag)) {
}

/**
 * @brief 查询句柄是否绑定了有效后台任务
 * @return 有效返回 true
 */
bool FGameAsyncTaskHandle::IsValid() const noexcept {
    return Task.IsValid();
}

/**
 * @brief 查询任务是否已被请求协同取消
 * @return 已被取消返回 true
 */
bool FGameAsyncTaskHandle::IsCancelled() const noexcept {
    return CancelFlag.IsValid() && CancelFlag->load(std::memory_order_acquire);
}

/**
 * @brief 查询后台任务是否已执行完成
 * @return 已完成或未绑定有效任务返回 true
 */
bool FGameAsyncTaskHandle::IsCompleted() const noexcept {
    return !Task.IsValid() || Task.IsCompleted();
}

/**
 * @brief 向当前后台任务发送协同取消请求
 * @return 首次成功触发取消返回 true
 */
bool FGameAsyncTaskHandle::Cancel() {
    if (!CancelFlag.IsValid()) {
        return false;
    }
    const bool bFirstCancel = !CancelFlag->exchange(true, std::memory_order_acq_rel);
    if (bFirstCancel) {
        GAMECORE_LOG(LogGameCoreAsync, Verbose, TEXT("【Async】FGameAsyncTaskHandle::Cancel 已标记协同取消。"));
    }
    return bFirstCancel;
}

/**
 * @brief 等待后台任务执行完毕（参与 UE TaskGraph 工作窃取回撤，零忙等自旋）
 */
void FGameAsyncTaskHandle::Wait() const {
    if (Task.IsValid()) {
        Task.Wait();
    }
}

/**
 * @brief 带超时等待后台任务执行完毕
 * @param Timeout 最大等待时长
 * @return 超时前任务完成返回 true
 */
bool FGameAsyncTaskHandle::WaitWithTimeout(FTimespan Timeout) const {
    if (!Task.IsValid()) {
        return true;
    }
    if (Task.Wait(Timeout)) {
        return true;
    }
    GAMECORE_LOG(LogGameCoreAsync, Warning, TEXT("【Async】FGameAsyncTaskHandle::WaitWithTimeout 超时（%.2f ms）。"), Timeout.GetTotalMilliseconds());
    return false;
}

/**
 * @brief 请求取消并等待当前后台任务退出（Stop 语义）
 * @param Timeout 最大等待时长
 * @return 超时前任务完成返回 true
 */
bool FGameAsyncTaskHandle::Stop(FTimespan Timeout) {
    Cancel();
    return WaitWithTimeout(Timeout);
}
