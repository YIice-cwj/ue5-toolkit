/**
 * @file FGameStatAcknowledgedDiff.h
 * @brief 网络复制差分去重器（纯 C++ · 首次到达与变化判定，零组件依赖）
 */

#pragma once

#include "CoreMinimal.h"
#include "Containers/TSortedVectorMap.h"
#include "Core/FGameFastTagKey.h"
#include "GameplayTagContainer.h"
#include "Stat/FGameStatTypes.h"
#include "Templates/Function.h"

/**
 * @brief 已确认数值差分记录器（8 字节当前/上限值对 + TSortedVectorMap + FastLess 整型二分零堆分配）
 */
struct GAMEGAMEPLAYCORE_API FGameStatAcknowledgedDiff {
    /**
     * @brief 判定本次有效值是否需要广播，并输出上一次已确认的数值（跨越属性下限边界时无视容差必播）
     * @param InStatTag 属性标签
     * @param InEffectiveCurrent 本次有效当前值
     * @param InEffectiveMax 本次有效上限
     * @param OutOldCurrent 输出上一次已确认的当前值；首次到达时等于本次当前值
     * @param OutOldMax 输出上一次已确认的上限；首次到达时等于本次上限
     * @param InMinThreshold 属性下限阈值（用于检测 <= 1e-4 残血跨越 Min 边界；默认 -MAX_flt 不触发边界判定）
     * @return 首次到达、跨越下限边界或数值发生变化返回 true；否则返回 false
     */
    [[nodiscard]] bool NeedsBroadcast(
        const FGameplayTag& InStatTag,
        float InEffectiveCurrent,
        float InEffectiveMax,
        float& OutOldCurrent,
        float& OutOldMax,
        float InMinThreshold = -MAX_flt
    ) const;

    /**
     * @brief 记录本次已广播的有效数值
     * @param InStatTag 属性标签
     * @param InCurrent 已确认的当前值
     * @param InMax 已确认的上限
     */
    void Record(const FGameplayTag& InStatTag, float InCurrent, float InMax);

    /**
     * @brief 移除指定标签的已确认记录
     * @param InStatTag 属性标签
     */
    void Remove(const FGameplayTag& InStatTag);

    /**
     * @brief 清理未满足保留谓词的已确认记录
     * @param IsKeyPresent 判定属性标签是否仍存在的谓词闭包
     */
    void PruneMissing(TFunctionRef<bool(const FGameplayTag&)> IsKeyPresent);

    /**
     * @brief 清空全部已确认记录
     */
    void Reset();

private:
    TSortedVectorMap<FGameFastTagKey, FGameStatEffectivePair, 8> Acknowledged;
};
