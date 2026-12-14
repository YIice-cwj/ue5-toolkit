/**
 * @file TPriorityArbitrator.h
 * @brief 多源优先级属性仲裁器模板（支持最高优先级覆盖、多源累加与链式乘算裁决）
 */

#pragma once

#include "CoreMinimal.h"

#include <concepts>

#include "Logging/GameCoreLog.h"

/**
 * @brief 属性仲裁求值模式
 */
enum class EPriorityArbitrationMode : uint8 {
    OverrideHighestPriority,
    Additive,
    Multiplicative
};

/**
 * @brief 泛型多通道优先级属性仲裁器模板
 * @tparam T 属性值类型
 */
template <typename T>
class TPriorityArbitrator {
public:
    using ValueType = T;

private:
    struct FChannelRecord {
        ValueType Value{};
        int32 Priority = 0;
        uint64 Sequence = 0;
    };

    struct FWinningMatch {
        FName ChannelName = NAME_None;
        const ValueType* ValuePtr = nullptr;
    };

    struct FChannelSortEntry {
        FName Name = NAME_None;
        const ValueType* ValuePtr = nullptr;

        bool operator<(const FChannelSortEntry& Other) const noexcept {
            return FNameLexicalLess()(Name, Other.Name);
        }
    };

public:
    /**
     * @brief 构造多源属性仲裁器实例并指定默认仲裁模式
     * @param InMode 仲裁模式（默认最高优先级抢占覆盖）
     */
    constexpr explicit TPriorityArbitrator(EPriorityArbitrationMode InMode = EPriorityArbitrationMode::OverrideHighestPriority) noexcept
        : ConfiguredMode(InMode) {
    }

    TPriorityArbitrator(const TPriorityArbitrator&) = delete;
    TPriorityArbitrator& operator=(const TPriorityArbitrator&) = delete;

    /**
     * @brief 移动构造函数（重置内部指针缓存，确保移动后无悬垂引用）
     * @param Other 源仲裁器引用
     */
    TPriorityArbitrator(TPriorityArbitrator&& Other) noexcept;

    /**
     * @brief 移动赋值运算符（重置内部指针缓存）
     * @param Other 源仲裁器引用
     * @return 自身引用
     */
    TPriorityArbitrator& operator=(TPriorityArbitrator&& Other) noexcept;

    /**
     * @brief 获取当前配置的仲裁模式
     * @return 仲裁模式枚举值
     */
    [[nodiscard]] constexpr EPriorityArbitrationMode GetMode() const noexcept {
        return ConfiguredMode;
    }

    /**
     * @brief 更新仲裁模式（保留正交的胜出者与带模式标签的聚合缓存）
     * @param InMode 新仲裁模式
     */
    void SetMode(EPriorityArbitrationMode InMode) noexcept {
        ConfiguredMode = InMode;
    }

    /**
     * @brief 注册或更新指定通道的属性值及其请求优先级
     * @param ChannelName 来源通道标识（NAME_None 将被忽略）
     * @param InValue 请求属性值
     * @param InPriority 优先级数值（仅在 OverrideHighestPriority 模式下生效，数值越大优先级越高，默认 0）
     */
    void SetChannel(const FName& ChannelName, const ValueType& InValue, int32 InPriority = 0) {
        SetChannelInternal(ChannelName, InValue, InPriority);
    }

    /**
     * @brief 注册或更新指定通道的属性值及其请求优先级（右值移动重载）
     * @param ChannelName 来源通道标识（NAME_None 将被忽略）
     * @param InValue 请求属性值右值
     * @param InPriority 优先级数值（仅在 OverrideHighestPriority 模式下生效，数值越大优先级越高，默认 0）
     */
    void SetChannel(const FName& ChannelName, ValueType&& InValue, int32 InPriority = 0) {
        SetChannelInternal(ChannelName, MoveTemp(InValue), InPriority);
    }

    /**
     * @brief 移除指定通道的请求条目
     * @param ChannelName 来源通道标识
     * @return 存在且成功移除返回 true，不存在或为空名返回 false
     */
    bool ClearChannel(const FName& ChannelName);

    /**
     * @brief 检查指定通道当前是否处于激活状态
     * @param ChannelName 来源通道标识
     * @return 存在激活请求返回 true
     */
    [[nodiscard]] bool HasChannel(const FName& ChannelName) const noexcept {
        return !ChannelName.IsNone() && Channels.Contains(ChannelName);
    }

    /**
     * @brief 获取当前所有已注册的活跃通道名称列表
     * @param OutChannelNames 输出通道名称数组
     * @return 活跃通道数量
     */
    int32 GetChannelNames(TArray<FName>& OutChannelNames) const {
        Channels.GenerateKeyArray(OutChannelNames);
        return OutChannelNames.Num();
    }

    /**
     * @brief 获取指定通道当前的请求值（可选语义）
     * @param ChannelName 来源通道标识
     * @return 包含属性值的可选对象，通道不存在时返回未设置
     */
    [[nodiscard]] TOptional<ValueType> GetChannelValue(const FName& ChannelName) const {
        if (const FChannelRecord* Record = Channels.Find(ChannelName)) {
            return TOptional<ValueType>(Record->Value);
        }
        return TOptional<ValueType>();
    }

    /**
     * @brief 获取指定通道当前的配置优先级（可选语义）
     * @param ChannelName 来源通道标识
     * @return 包含优先级的可选对象，通道不存在时返回未设置
     */
    [[nodiscard]] TOptional<int32> GetChannelPriority(const FName& ChannelName) const {
        if (const FChannelRecord* Record = Channels.Find(ChannelName)) {
            return TOptional<int32>(Record->Priority);
        }
        return TOptional<int32>();
    }

    /**
     * @brief 计算并返回当前生效的最终仲裁值（基于构造期配置或 SetMode 设定的仲裁模式计算）
     * @param DefaultValue 当所有通道为空时的默认回退值；在 Additive 与 Multiplicative 模式下同时作为累加/累乘的初始基准值
     * @return 综合仲裁后的最终属性值
     */
    [[nodiscard]] ValueType GetEffectiveValue(const ValueType& DefaultValue) const {
        return GetEffectiveValue(DefaultValue, ConfiguredMode);
    }

    /**
     * @brief 计算并返回当前生效的最终仲裁值（显式指定仲裁模式求值）
     * @param DefaultValue 当所有通道为空时的默认回退值；在 Additive 与 Multiplicative 模式下同时作为累加/累乘的初始基准值
     * @param Mode 显式指定的仲裁模式
     * @return 综合仲裁后的最终属性值
     */
    [[nodiscard]] ValueType GetEffectiveValue(const ValueType& DefaultValue, EPriorityArbitrationMode Mode) const;

    /**
     * @brief 查询当前在最高优先级模式下胜出的通道名称
     * @return 胜出通道标识，若无有效通道则返回 NAME_None
     */
    [[nodiscard]] FName GetWinningChannel() const noexcept {
        return FindWinner().ChannelName;
    }

    /**
     * @brief 清空所有已注册的通道请求与聚合缓存
     */
    void Reset();

    /**
     * @brief 查询当前处于活跃状态的通道数量
     * @return 活跃通道数
     */
    [[nodiscard]] int32 Num() const noexcept {
        return Channels.Num();
    }

    /**
     * @brief 查询当前是否无任何活跃通道
     * @return 无活跃通道返回 true
     */
    [[nodiscard]] bool IsEmpty() const noexcept {
        return Channels.IsEmpty();
    }

private:
    /**
     * @brief 通道注册或更新统一内部实现
     * @tparam U 值转发类型
     * @param ChannelName 来源通道标识
     * @param InValue 请求属性值
     * @param InPriority 优先级数值
     */
    template <typename U>
    void SetChannelInternal(const FName& ChannelName, U&& InValue, int32 InPriority);

    /**
     * @brief 按目标聚合模式执行确定性多源累加或累乘求值（若类型不支持相应运算则仅告警一次并回退最高优先级）
     * @tparam TargetMode 聚合目标模式（Additive 或 Multiplicative）
     * @param DefaultValue 初始基准值
     * @return 聚合求值结果或最高优先级胜出值
     */
    template <EPriorityArbitrationMode TargetMode>
    [[nodiscard]] ValueType EvaluateAggregation(const ValueType& DefaultValue) const;

    /**
     * @brief 按通道名称字典序重建确定性聚合指针缓存
     */
    void RebuildAggregationPointers() const;

    /**
     * @brief 计算并缓存最高优先级胜出通道（优先级相同时按最近写入序号胜出）
     * @return 胜出通道名与值指针快照
     */
    [[nodiscard]] FWinningMatch FindWinner() const noexcept;

private:
    TMap<FName, FChannelRecord> Channels;
    EPriorityArbitrationMode ConfiguredMode = EPriorityArbitrationMode::OverrideHighestPriority;
    uint64 CurrentSequence = 0;
    mutable FName CachedWinnerChannel = NAME_None;
    mutable const ValueType* CachedWinnerValuePtr = nullptr;
    mutable bool bWinnerCacheDirty = true;

    mutable TArray<const ValueType*, TInlineAllocator<16>> SortedValuePtrsCache;
    mutable ValueType CachedAggregationBaseValue{};
    mutable ValueType CachedAggregationResult{};
    mutable EPriorityArbitrationMode CachedAggregationMode = EPriorityArbitrationMode::OverrideHighestPriority;
    mutable bool bAggregationStructureDirty = true;
    mutable bool bAggregationCacheDirty = true;
};

template <typename T>
TPriorityArbitrator<T>::TPriorityArbitrator(TPriorityArbitrator&& Other) noexcept
    : Channels(MoveTemp(Other.Channels))
    , ConfiguredMode(Other.ConfiguredMode)
    , CurrentSequence(Other.CurrentSequence)
    , CachedWinnerChannel(Other.CachedWinnerChannel)
    , CachedWinnerValuePtr(nullptr)
    , bWinnerCacheDirty(true)
    , CachedAggregationBaseValue(MoveTemp(Other.CachedAggregationBaseValue))
    , CachedAggregationResult(MoveTemp(Other.CachedAggregationResult))
    , CachedAggregationMode(Other.CachedAggregationMode)
    , bAggregationStructureDirty(true)
    , bAggregationCacheDirty(true) {
    SortedValuePtrsCache.Reset();
    Other.SortedValuePtrsCache.Reset();
    Other.CachedWinnerValuePtr = nullptr;
    Other.bWinnerCacheDirty = true;
    Other.bAggregationStructureDirty = true;
    Other.bAggregationCacheDirty = true;
}

template <typename T>
TPriorityArbitrator<T>& TPriorityArbitrator<T>::operator=(TPriorityArbitrator&& Other) noexcept {
    if (this != &Other) {
        Channels = MoveTemp(Other.Channels);
        ConfiguredMode = Other.ConfiguredMode;
        CurrentSequence = Other.CurrentSequence;
        CachedWinnerChannel = Other.CachedWinnerChannel;
        CachedWinnerValuePtr = nullptr;
        bWinnerCacheDirty = true;
        CachedAggregationBaseValue = MoveTemp(Other.CachedAggregationBaseValue);
        CachedAggregationResult = MoveTemp(Other.CachedAggregationResult);
        CachedAggregationMode = Other.CachedAggregationMode;
        bAggregationStructureDirty = true;
        bAggregationCacheDirty = true;
        SortedValuePtrsCache.Reset();
        Other.SortedValuePtrsCache.Reset();
        Other.CachedWinnerValuePtr = nullptr;
        Other.bWinnerCacheDirty = true;
        Other.bAggregationStructureDirty = true;
        Other.bAggregationCacheDirty = true;
    }
    return *this;
}

template <typename T>
bool TPriorityArbitrator<T>::ClearChannel(const FName& ChannelName) {
    if (ChannelName.IsNone()) {
        return false;
    }
    if (Channels.Remove(ChannelName) > 0) {
        CachedWinnerValuePtr = nullptr;
        bWinnerCacheDirty = true;
        bAggregationStructureDirty = true;
        bAggregationCacheDirty = true;
        return true;
    }
    return false;
}

template <typename T>
typename TPriorityArbitrator<T>::ValueType TPriorityArbitrator<T>::GetEffectiveValue(
    const ValueType& DefaultValue,
    EPriorityArbitrationMode Mode
) const {
    if (Channels.IsEmpty()) {
        return DefaultValue;
    }

    switch (Mode) {
    case EPriorityArbitrationMode::OverrideHighestPriority: {
        const FWinningMatch Winner = FindWinner();
        check(Winner.ValuePtr != nullptr);
        return *Winner.ValuePtr;
    }
    case EPriorityArbitrationMode::Additive:
        return EvaluateAggregation<EPriorityArbitrationMode::Additive>(DefaultValue);
    case EPriorityArbitrationMode::Multiplicative:
        return EvaluateAggregation<EPriorityArbitrationMode::Multiplicative>(DefaultValue);
    default:
        checkNoEntry();
        return DefaultValue;
    }
}

template <typename T>
void TPriorityArbitrator<T>::Reset() {
    Channels.Empty();
    CurrentSequence = 0;
    CachedWinnerChannel = NAME_None;
    CachedWinnerValuePtr = nullptr;
    bWinnerCacheDirty = true;
    SortedValuePtrsCache.Reset();
    CachedAggregationBaseValue = ValueType{};
    CachedAggregationResult = ValueType{};
    bAggregationStructureDirty = true;
    bAggregationCacheDirty = true;
}

template <typename T>
template <typename U>
void TPriorityArbitrator<T>::SetChannelInternal(const FName& ChannelName, U&& InValue, int32 InPriority) {
    if (ChannelName.IsNone()) {
        GAMECORE_LOG(LogGameCoreState, Verbose, TEXT("【仲裁器】TPriorityArbitrator::SetChannel 忽略空通道名称 NAME_None。"));
        return;
    }
    if (FChannelRecord* ExistingRecord = Channels.Find(ChannelName)) {
        ExistingRecord->Value = Forward<U>(InValue);
        ExistingRecord->Priority = InPriority;
        ExistingRecord->Sequence = ++CurrentSequence;
        bWinnerCacheDirty = true;
        bAggregationCacheDirty = true;
        return;
    }

    FChannelRecord NewRecord;
    NewRecord.Value = Forward<U>(InValue);
    NewRecord.Priority = InPriority;
    NewRecord.Sequence = ++CurrentSequence;
    Channels.Add(ChannelName, MoveTemp(NewRecord));
    bWinnerCacheDirty = true;
    bAggregationStructureDirty = true;
    bAggregationCacheDirty = true;
}

template <typename T>
template <EPriorityArbitrationMode TargetMode>
typename TPriorityArbitrator<T>::ValueType TPriorityArbitrator<T>::EvaluateAggregation(const ValueType& DefaultValue) const {
    constexpr bool bIsAdditive = (TargetMode == EPriorityArbitrationMode::Additive);
    constexpr bool bSupported = bIsAdditive
        ? requires(ValueType A, const ValueType& B) { { A + B } -> std::convertible_to<ValueType>; }
        : requires(ValueType A, const ValueType& B) { { A * B } -> std::convertible_to<ValueType>; };

    if constexpr (bSupported) {
        if constexpr (std::equality_comparable<ValueType>) {
            if (!bAggregationCacheDirty
                && CachedAggregationMode == TargetMode
                && CachedAggregationBaseValue == DefaultValue) {
                return CachedAggregationResult;
            }
        }
        if (bAggregationStructureDirty) {
            RebuildAggregationPointers();
            bAggregationStructureDirty = false;
        }
        ValueType Accum = DefaultValue;
        for (const ValueType* ValPtr : SortedValuePtrsCache) {
            if constexpr (bIsAdditive) {
                Accum = Accum + *ValPtr;
            } else {
                Accum = Accum * (*ValPtr);
            }
        }
        if constexpr (std::equality_comparable<ValueType>) {
            CachedAggregationBaseValue = DefaultValue;
            CachedAggregationResult = Accum;
            CachedAggregationMode = TargetMode;
            bAggregationCacheDirty = false;
        }
        return Accum;
    } else {
        GAMECORE_LOG_ONCE(
            LogGameCoreState,
            Warning,
            TEXT("【仲裁器】TPriorityArbitrator 当前类型不支持 %s 模式，回退为最高优先级裁决。"),
            bIsAdditive ? TEXT("Additive 累加") : TEXT("Multiplicative 累乘")
        );
        const FWinningMatch Winner = FindWinner();
        check(Winner.ValuePtr != nullptr);
        return *Winner.ValuePtr;
    }
}

template <typename T>
void TPriorityArbitrator<T>::RebuildAggregationPointers() const {
    TArray<FChannelSortEntry, TInlineAllocator<16>> SortedEntries;
    SortedEntries.Reserve(Channels.Num());
    for (const auto& Pair : Channels) {
        SortedEntries.Add(FChannelSortEntry{Pair.Key, &Pair.Value.Value});
    }
    SortedEntries.Sort();

    SortedValuePtrsCache.Reset();
    SortedValuePtrsCache.Reserve(SortedEntries.Num());
    for (const FChannelSortEntry& Entry : SortedEntries) {
        SortedValuePtrsCache.Add(Entry.ValuePtr);
    }
}

template <typename T>
typename TPriorityArbitrator<T>::FWinningMatch TPriorityArbitrator<T>::FindWinner() const noexcept {
    if (Channels.IsEmpty()) {
        CachedWinnerChannel = NAME_None;
        CachedWinnerValuePtr = nullptr;
        bWinnerCacheDirty = false;
        return FWinningMatch();
    }

    if (!bWinnerCacheDirty) {
        return FWinningMatch{CachedWinnerChannel, CachedWinnerValuePtr};
    }

    int32 HighestPriority = TNumericLimits<int32>::Lowest();
    uint64 LatestSequence = 0;
    FWinningMatch Result;

    for (const auto& Pair : Channels) {
        const FChannelRecord& Rec = Pair.Value;
        const bool bIsHigherPriority = Rec.Priority > HighestPriority;
        const bool bIsTieBreak = (Rec.Priority == HighestPriority && Rec.Sequence > LatestSequence);
        if (!bIsHigherPriority && !bIsTieBreak) {
            continue;
        }
        HighestPriority = Rec.Priority;
        LatestSequence = Rec.Sequence;
        Result.ChannelName = Pair.Key;
        Result.ValuePtr = &Rec.Value;
    }

    CachedWinnerChannel = Result.ChannelName;
    CachedWinnerValuePtr = Result.ValuePtr;
    bWinnerCacheDirty = false;
    return Result;
}
