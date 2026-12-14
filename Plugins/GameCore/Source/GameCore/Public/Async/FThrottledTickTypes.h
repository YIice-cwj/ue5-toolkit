/**
 * @file FThrottledTickTypes.h
 * @brief 分级节流心跳调度频率枚举定义（操作句柄见 Async/FThrottledTickHandle.h）
 */

#pragma once

#include "CoreMinimal.h"

#include "FThrottledTickTypes.generated.h"

/**
 * @brief 预设分级节流心跳频率枚举
 */
UENUM(BlueprintType)
enum class EThrottledRate : uint8 {
    /**
     * @brief 每帧更新（全速无节流）
     */
    EveryFrame = 0,
    /**
     * @brief 约 30Hz 更新（间隔约 0.033s）
     */
    Rate30Hz = 1,
    /**
     * @brief 约 10Hz 更新（间隔约 0.1s）
     */
    Rate10Hz = 2,
    /**
     * @brief 约 2Hz 更新（间隔约 0.5s）
     */
    Rate2Hz = 3,
    /**
     * @brief 约 1Hz 更新（间隔约 1.0s）
     */
    Rate1Hz = 4
};
