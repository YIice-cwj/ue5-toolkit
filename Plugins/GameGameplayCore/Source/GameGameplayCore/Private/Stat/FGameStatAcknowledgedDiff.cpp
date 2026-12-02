/**
 * @file FGameStatAcknowledgedDiff.cpp
 * @brief 网络复制差分去重器实现
 */

#include "Stat/FGameStatAcknowledgedDiff.h"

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
bool FGameStatAcknowledgedDiff::NeedsBroadcast(
    const FGameplayTag& InStatTag,
    float InEffectiveCurrent,
    float InEffectiveMax,
    float& OutOldCurrent,
    float& OutOldMax,
    float InMinThreshold
) const {
    const FGameStatEffectivePair* Previous = Acknowledged.Find(FGameFastTagKey(InStatTag));
    if (Previous == nullptr) {
        OutOldCurrent = InEffectiveCurrent;
        OutOldMax = InEffectiveMax;
        return true;
    }

    OutOldCurrent = Previous->Current;
    OutOldMax = Previous->Max;
    const bool bCrossedMinBoundary = (Previous->Current > InMinThreshold) != (InEffectiveCurrent > InMinThreshold);
    return bCrossedMinBoundary
        || !FMath::IsNearlyEqual(Previous->Current, InEffectiveCurrent)
        || !FMath::IsNearlyEqual(Previous->Max, InEffectiveMax);
}

/**
 * @brief 记录本次已广播的有效数值
 * @param InStatTag 属性标签
 * @param InCurrent 已确认的当前值
 * @param InMax 已确认的上限
 */
void FGameStatAcknowledgedDiff::Record(const FGameplayTag& InStatTag, float InCurrent, float InMax) {
    FGameStatEffectivePair& Entry = Acknowledged.FindOrAdd(FGameFastTagKey(InStatTag));
    Entry.Current = InCurrent;
    Entry.Max = InMax;
}

/**
 * @brief 移除指定标签的已确认记录
 * @param InStatTag 属性标签
 */
void FGameStatAcknowledgedDiff::Remove(const FGameplayTag& InStatTag) {
    Acknowledged.Remove(FGameFastTagKey(InStatTag));
}

/**
 * @brief 清理未满足保留谓词的已确认记录
 * @param IsKeyPresent 判定属性标签是否仍存在的谓词闭包
 */
void FGameStatAcknowledgedDiff::PruneMissing(TFunctionRef<bool(const FGameplayTag&)> IsKeyPresent) {
    for (int32 Index = Acknowledged.Num() - 1; Index >= 0; --Index) {
        const FGameFastTagKey Key = Acknowledged.GetEntries()[Index].Key;
        if (!IsKeyPresent(Key.Tag)) {
            Acknowledged.Remove(Key);
        }
    }
}

/**
 * @brief 清空全部已确认记录
 */
void FGameStatAcknowledgedDiff::Reset() {
    Acknowledged.Reset();
}
