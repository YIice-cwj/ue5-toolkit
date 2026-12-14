/**
 * @file FGameCoroAwaiters.h
 * @brief GameCore C++20 协程挂起原语汇总头（逐类拆分为独立头文件，统一在此聚合导出）
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FNextFrameAwaiter.h"
#include "Async/FSwitchToBackgroundAwaiter.h"
#include "Async/FSwitchToGameThreadAwaiter.h"
#include "Async/FWaitSecondsAwaiter.h"
#include "Async/FWaitUntilAwaiter.h"
#include "Async/FYieldTimeSliceAwaiter.h"
#include "Async/GameCoroTypes.h"
#include "Async/TRunOnBackgroundAwaiter.h"

namespace Game::Coro {

/**
 * @brief 在协程内绑定宿主 UObject 弱引用与可选协同取消令牌（宿主为空或已销毁时在挂起点立即自毁协程帧）
 * @param InOwner 宿主 UObject 指针
 * @param InToken 可选外部协同取消令牌
 * @return 上下文绑定描述符
 */
[[nodiscard]] inline FGameCoroContextBinding BindContext(
    UObject* InOwner,
    FCancellationToken InToken = FCancellationToken::None()
) noexcept {
    FGameCoroContextBinding Binding;
    Binding.Owner = TWeakObjectPtr<UObject>(InOwner);
    Binding.Token = MoveTemp(InToken);
    Binding.bHasOwner = true;
    return Binding;
}

/**
 * @brief 在无 UObject 宿主的纯 C++ 协程内绑定协同取消令牌
 * @param InToken 协同取消令牌
 * @return 上下文绑定描述符
 */
[[nodiscard]] inline FGameCoroContextBinding BindCancellationToken(FCancellationToken InToken) noexcept {
    FGameCoroContextBinding Binding;
    Binding.Token = MoveTemp(InToken);
    Binding.bHasOwner = false;
    return Binding;
}

} // namespace Game::Coro
