/**
 * @file GameCoroTypes.h
 * @brief GameCore C++20 协程生命周期状态与上下文绑定基础类型定义
 */

#pragma once

#include "CoreMinimal.h"
#include "Async/FCancellationToken.h"
#include "UObject/WeakObjectPtrTemplates.h"

class UObject;

/**
 * @brief 协程运行生命周期状态枚举
 */
enum class EGameCoroStatus : uint8 {
    Running = 0,
    Completed = 1,
    Cancelled = 2
};

/**
 * @brief 协程内宿主弱引用与协同取消令牌绑定描述符
 */
struct GAMECORE_API FGameCoroContextBinding {
    TWeakObjectPtr<UObject> Owner;
    FCancellationToken Token;
    bool bHasOwner = false;
};
