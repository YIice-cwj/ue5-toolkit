/**
 * @file FGameAsyncTaskHandle.h
 * @brief 后台异步任务控制句柄（支持主动 Cancel / Wait / WaitWithTimeout / Stop）
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/Timespan.h"
#include "Tasks/Task.h"
#include "Templates/SharedPointer.h"

#include <atomic>

/**
 * @brief 后台异步任务控制句柄（封装 UE::Tasks::FTask 与轻量原子取消标志，支持主动 Cancel / Wait / Stop）
 */
class GAMECORE_API FGameAsyncTaskHandle {
public:
    FGameAsyncTaskHandle() = default;

    /**
     * @brief 构造绑定底层任务与轻量原子取消标志的异步任务句柄
     * @param InTask 底层 UE Tasks 句柄
     * @param InCancelFlag 任务级原子取消标志
     */
    FGameAsyncTaskHandle(
        UE::Tasks::FTask InTask,
        TSharedPtr<std::atomic<bool>, ESPMode::ThreadSafe> InCancelFlag
    ) noexcept;

    /**
     * @brief 查询句柄是否绑定了有效后台任务
     * @return 有效返回 true
     */
    [[nodiscard]] bool IsValid() const noexcept;

    /**
     * @brief 布尔显式类型转换操作符（等价于 IsValid()）
     * @return 句柄有效返回 true
     */
    [[nodiscard]] explicit operator bool() const noexcept {
        return IsValid();
    }

    /**
     * @brief 查询任务是否已被请求协同取消
     * @return 已被取消返回 true
     */
    [[nodiscard]] bool IsCancelled() const noexcept;

    /**
     * @brief 查询后台任务是否已执行完成
     * @return 已完成或未绑定有效任务返回 true
     */
    [[nodiscard]] bool IsCompleted() const noexcept;

    /**
     * @brief 向当前后台任务发送协同取消请求
     * @return 首次成功触发取消返回 true
     */
    bool Cancel();

    /**
     * @brief 等待后台任务执行完毕（参与 UE TaskGraph 工作窃取回撤，零忙等自旋）
     */
    void Wait() const;

    /**
     * @brief 带超时等待后台任务执行完毕
     * @param Timeout 最大等待时长
     * @return 超时前任务完成返回 true
     */
    [[nodiscard]] bool WaitWithTimeout(FTimespan Timeout) const;

    /**
     * @brief 请求取消并等待当前后台任务退出（Stop 语义）
     * @param Timeout 最大等待时长
     * @return 超时前任务完成返回 true
     */
    bool Stop(FTimespan Timeout = FTimespan::FromSeconds(2.0));

private:
    UE::Tasks::FTask Task;
    TSharedPtr<std::atomic<bool>, ESPMode::ThreadSafe> CancelFlag;
};
