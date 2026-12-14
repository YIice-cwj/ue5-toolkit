/**
 * @file TVersionedCache.h
 * @brief 三策略聚合缓存模板（Eager / Lazy / LRU）：不可变条目值 + 索引节点池 + 引用计数锁外安全析构
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"

#include "Cache/FCachePolicy.h"
#include "Cache/FLruIndexPool.h"
#include "Logging/GameCoreLog.h"

/**
 * @brief 三策略缓存容器模板（支持 Eager / Lazy / LRU 自适应切换与并发读写安全）
 * @tparam T 缓存值类型
 */
template<typename T>
class TVersionedCache {
public:
    using ValueType = T;
    using ValueTypePtr = TSharedPtr<const ValueType>;

private:
    struct FCacheEntry {
        ValueTypePtr Value;
        int32 LruNodeIndex = INDEX_NONE;
    };

    using EntryMap = TMap<FName, FCacheEntry>;

    /**
     * @brief 待析构旧状态（在锁内转移所有权，出锁后离开作用域自然析构，消除锁内析构延迟与自死锁）
     */
    struct FRetiredStorage {
        TSet<FName> ValidKeys;
        EntryMap Entries;
        TMap<FName, uint64> KeyInvalidationEpochs;
        TFunction<ValueType(FName Key)> BuildFn;
    };

    static constexpr int32 MaxBuildRetries = 8;

public:
    /**
     * @brief 构造三策略缓存容器实例
     * @param Domain 缓存业务域名称（用于解析缓存策略）
     */
    explicit TVersionedCache(const FName& Domain);

    ~TVersionedCache() = default;
    TVersionedCache(const TVersionedCache&) = delete;
    TVersionedCache& operator=(const TVersionedCache&) = delete;
    TVersionedCache(TVersionedCache&&) = delete;
    TVersionedCache& operator=(TVersionedCache&&) = delete;

    /**
     * @brief 预热重构入口：传入主表全部键与单条构建闭包（空键 NAME_None 自动过滤）
     * @param AllKeys 主表包含的全部键名列表
     * @param InBuildFn 单条条目构建函数（入参为条目键，返回构建后的数据实例；为空时等同于 Reset）
     */
    void Rebuild(const TArray<FName>& AllKeys, TFunction<ValueType(FName Key)> InBuildFn);

    /**
     * @brief 安全持有查找（并发安全，返回共享指针以保证脱锁生命周期安全）
     * @param Key 目标缓存键
     * @return 缓存数据只读共享指针；若未命中且惰性构建失败则返回空指针
     */
    [[nodiscard]] ValueTypePtr FindShared(FName Key) const;

    /**
     * @brief 清空并重置缓存容器的所有内部状态与已缓存数据
     */
    void Reset();

    /**
     * @brief 精确失效单个键的缓存数据（仅推进该键失效代次，不干扰无关并发键的惰性构建）
     * @param Key 待失效的目标缓存键
     * @return 成功剔除已缓存条目返回 true；若该键原本未缓存则返回 false
     */
    bool Invalidate(FName Key);

    /**
     * @brief 获取当前有效缓存条目数量
     * @return 活跃条目数
     */
    [[nodiscard]] int32 Num() const;

    /**
     * @brief 检查缓存容器是否为空
     * @return 为空返回 true
     */
    [[nodiscard]] bool IsEmpty() const;

    /**
     * @brief 检查指定键当前是否已存在于有效缓存中（不触发惰性构建）
     * @param Key 目标缓存键
     * @return 已缓存返回 true
     */
    [[nodiscard]] bool Contains(FName Key) const;

    /**
     * @brief 获取当前生效的缓存策略
     * @return 当前缓存策略枚举
     */
    [[nodiscard]] ECacheStrategy GetEffectiveStrategy() const;

    /**
     * @brief 获取当前缓存容器绑定的业务域名称
     * @return 域名称
     */
    [[nodiscard]] const FName& GetDomain() const noexcept {
        return Domain;
    }

    /**
     * @brief 获取当前重构代次（随 Rebuild / Reset 递增，用于代际追踪与可观测性）
     * @return 递增重构代次序号
     */
    [[nodiscard]] uint64 GetGeneration() const noexcept;

private:
    /**
     * @brief 在持有写锁的前提下转移现有存储所有权以供出锁析构，并重置底层状态
     * @return 待出锁析构的旧存储对象
     */
    FRetiredStorage RetireAllStorage();

    /**
     * @brief 在持有写锁的前提下写入惰性或 LRU 构建完成的条目，并将被淘汰条目的共享指针移交调用方锁外析构
     * @param Key 目标缓存键
     * @param Built 已构建完成的共享值指针
     * @param OutRetiredValues 输出被 LRU 淘汰待出锁析构的值指针数组
     */
    void InsertBuiltEntryLocked(
        FName Key,
        const ValueTypePtr& Built,
        TArray<ValueTypePtr>& OutRetiredValues
    ) const;

    /**
     * @brief 按 Eager 策略在锁外批量预构建全量只读缓存条目映射
     * @param Keys 已去重的有效键集合
     * @param Fn 单条构建闭包
     * @return 构建完成的只读条目映射
     */
    static EntryMap BuildEagerEntries(const TSet<FName>& Keys, const TFunction<ValueType(FName Key)>& Fn);

    /**
     * @brief 结合配置策略与主表总行数解析最终生效的缓存策略
     * @param Policy 已解析的域缓存策略
     * @param RowCount 主表总行数
     * @return 生效的策略枚举值
     */
    static ECacheStrategy ResolveEffectiveStrategy(const FCachePolicy& Policy, int32 RowCount);

    /**
     * @brief 获取缓存策略枚举的可读名称字面量
     * @param Strategy 策略枚举（须为 Eager/Lazy/Lru）
     * @return 策略名称静态字符串
     */
    static const TCHAR* StrategyToString(ECacheStrategy Strategy) noexcept;

private:
    FName Domain;
    FCachePolicy Policy;
    int32 CachedLruCapacity = static_cast<int32>(FCachePolicy::DefaultLruCapacity);
    ECacheStrategy EffectiveStrategy = ECacheStrategy::Eager;
    TFunction<ValueType(FName Key)> BuildFn;

    uint64 Generation = 0;

    mutable FRWLock CacheLock;
    mutable TSet<FName> ValidKeys;
    mutable EntryMap Entries;
    mutable TMap<FName, uint64> KeyInvalidationEpochs;
    mutable FLruIndexPool LruPool;
};

template<typename T>
TVersionedCache<T>::TVersionedCache(const FName& Domain)
    : Domain(Domain) {
}

template<typename T>
void TVersionedCache<T>::Rebuild(const TArray<FName>& AllKeys, TFunction<ValueType(FName Key)> InBuildFn) {
    if (!InBuildFn) {
        GAMECORE_LOG(LogGameCoreCache, Verbose, TEXT("【版本缓存】域 [%s] 收到空构建闭包，已执行 Reset()。"), *Domain.ToString());
        Reset();
        return;
    }

    FCachePolicy NewPolicy = FCachePolicy::Resolve(Domain);
    const int32 ClampedCapacity = NewPolicy.GetClampedLruCapacity();

    TSet<FName> BuiltValidKeys;
    BuiltValidKeys.Reserve(AllKeys.Num());
    for (const FName& Key : AllKeys) {
        if (!Key.IsNone()) {
            BuiltValidKeys.Add(Key);
        }
    }

    const int32 ValidKeyCount = BuiltValidKeys.Num();
    const ECacheStrategy NewStrategy = ResolveEffectiveStrategy(NewPolicy, ValidKeyCount);
    EntryMap BuiltEntries;
    if (NewStrategy == ECacheStrategy::Eager) {
        BuiltEntries = BuildEagerEntries(BuiltValidKeys, InBuildFn);
    }

    FRetiredStorage Retired;
    uint64 NewGeneration = 0;
    {
        FWriteScopeLock WriteLock(CacheLock);
        Retired = RetireAllStorage();
        NewGeneration = ++Generation;
        Policy = NewPolicy;
        CachedLruCapacity = ClampedCapacity;
        EffectiveStrategy = NewStrategy;
        if (NewStrategy == ECacheStrategy::Eager) {
            Entries = MoveTemp(BuiltEntries);
        } else {
            BuildFn = MoveTemp(InBuildFn);
            ValidKeys = MoveTemp(BuiltValidKeys);
            if (NewStrategy == ECacheStrategy::Lru) {
                const int32 ReserveCount = FMath::Min(ValidKeyCount, ClampedCapacity);
                Entries.Reserve(ReserveCount);
                LruPool.Reserve(ReserveCount);
            }
        }
    }

    GAMECORE_LOG(
        LogGameCoreCache,
        Verbose,
        TEXT("【版本缓存】域 [%s] 完成 Rebuild：生效策略=%s，有效键数=%d，LRU上限=%d，代次=%llu"),
        *Domain.ToString(),
        StrategyToString(NewStrategy),
        ValidKeyCount,
        ClampedCapacity,
        NewGeneration
    );
}

template<typename T>
typename TVersionedCache<T>::ValueTypePtr TVersionedCache<T>::FindShared(FName Key) const {
    if (Key.IsNone()) {
        return ValueTypePtr();
    }

    for (int32 Attempt = 0; Attempt < MaxBuildRetries; ++Attempt) {
        TFunction<ValueType(FName Key)> LocalBuildFn;
        uint64 ObservedGeneration = 0;
        uint64 ObservedKeyEpoch = 0;
        {
            FReadScopeLock ReadLock(CacheLock);
            ObservedGeneration = Generation;
            if (const FCacheEntry* Found = Entries.Find(Key)) {
                if (EffectiveStrategy == ECacheStrategy::Lru) {
                    LruPool.MarkReferencedByIndex(Found->LruNodeIndex);
                }
                return Found->Value;
            }
            if (EffectiveStrategy == ECacheStrategy::Eager || !ValidKeys.Contains(Key)) {
                return ValueTypePtr();
            }
            ObservedKeyEpoch = KeyInvalidationEpochs.FindRef(Key);
            LocalBuildFn = BuildFn;
        }

        const ValueTypePtr Built = MakeShared<const ValueType>(LocalBuildFn(Key));
        TArray<ValueTypePtr> RetiredValues;
        ValueTypePtr ResolvedValue;
        bool bShouldRetry = false;
        {
            FWriteScopeLock WriteLock(CacheLock);
            if (Generation != ObservedGeneration || KeyInvalidationEpochs.FindRef(Key) != ObservedKeyEpoch) {
                bShouldRetry = true;
            } else if (const FCacheEntry* Found = Entries.Find(Key)) {
                if (EffectiveStrategy == ECacheStrategy::Lru) {
                    LruPool.TouchByIndex(Found->LruNodeIndex);
                }
                ResolvedValue = Found->Value;
            } else {
                InsertBuiltEntryLocked(Key, Built, RetiredValues);
                ResolvedValue = Built;
            }
        }
        if (!bShouldRetry) {
            return ResolvedValue;
        }
    }

    GAMECORE_LOG(
        LogGameCoreCache,
        Warning,
        TEXT("【版本缓存】域 [%s] 键 [%s] 惰性构建重试 %d 次后仍因并发失效未能落库。"),
        *Domain.ToString(),
        *Key.ToString(),
        MaxBuildRetries
    );
    return ValueTypePtr();
}

template<typename T>
void TVersionedCache<T>::Reset() {
    FRetiredStorage Retired;
    uint64 NewGeneration = 0;
    {
        FWriteScopeLock WriteLock(CacheLock);
        Retired = RetireAllStorage();
        NewGeneration = ++Generation;
    }
    GAMECORE_LOG(LogGameCoreCache, Verbose, TEXT("【版本缓存】域 [%s] 已重置清空，当前代次=%llu。"), *Domain.ToString(), NewGeneration);
}

template<typename T>
bool TVersionedCache<T>::Invalidate(FName Key) {
    if (Key.IsNone()) {
        return false;
    }
    ValueTypePtr RetiredValue;
    bool bRemoved = false;
    {
        FWriteScopeLock WriteLock(CacheLock);
        if (FCacheEntry RemovedEntry; Entries.RemoveAndCopyValue(Key, RemovedEntry)) {
            RetiredValue = MoveTemp(RemovedEntry.Value);
            bRemoved = true;
            if (EffectiveStrategy == ECacheStrategy::Lru) {
                LruPool.Remove(Key);
            }
        }
        if (EffectiveStrategy != ECacheStrategy::Eager && ValidKeys.Contains(Key)) {
            ++KeyInvalidationEpochs.FindOrAdd(Key);
        }
    }
    return bRemoved;
}

template<typename T>
int32 TVersionedCache<T>::Num() const {
    FReadScopeLock ReadLock(CacheLock);
    return Entries.Num();
}

template<typename T>
bool TVersionedCache<T>::IsEmpty() const {
    FReadScopeLock ReadLock(CacheLock);
    return Entries.IsEmpty();
}

template<typename T>
bool TVersionedCache<T>::Contains(FName Key) const {
    if (Key.IsNone()) {
        return false;
    }
    FReadScopeLock ReadLock(CacheLock);
    return Entries.Contains(Key);
}

template<typename T>
ECacheStrategy TVersionedCache<T>::GetEffectiveStrategy() const {
    FReadScopeLock ReadLock(CacheLock);
    return EffectiveStrategy;
}

template<typename T>
uint64 TVersionedCache<T>::GetGeneration() const noexcept {
    FReadScopeLock ReadLock(CacheLock);
    return Generation;
}

template<typename T>
typename TVersionedCache<T>::FRetiredStorage TVersionedCache<T>::RetireAllStorage() {
    FRetiredStorage Retired;
    Retired.ValidKeys = MoveTemp(ValidKeys);
    Retired.Entries = MoveTemp(Entries);
    Retired.KeyInvalidationEpochs = MoveTemp(KeyInvalidationEpochs);
    Retired.BuildFn = MoveTemp(BuildFn);
    LruPool.Reset();
    EffectiveStrategy = ECacheStrategy::Eager;
    return Retired;
}

template<typename T>
void TVersionedCache<T>::InsertBuiltEntryLocked(
    FName Key,
    const ValueTypePtr& Built,
    TArray<ValueTypePtr>& OutRetiredValues
) const {
    int32 NodeIndex = INDEX_NONE;
    if (EffectiveStrategy == ECacheStrategy::Lru) {
        while (Entries.Num() >= CachedLruCapacity) {
            const FName VictimKey = LruPool.EvictTail();
            check(!VictimKey.IsNone());
            if (FCacheEntry EvictedEntry; Entries.RemoveAndCopyValue(VictimKey, EvictedEntry)) {
                if (EvictedEntry.Value.IsValid()) {
                    OutRetiredValues.Add(MoveTemp(EvictedEntry.Value));
                }
            }
        }
        NodeIndex = LruPool.PushHead(Key);
    }
    Entries.Add(Key, FCacheEntry{Built, NodeIndex});
}

template<typename T>
typename TVersionedCache<T>::EntryMap TVersionedCache<T>::BuildEagerEntries(
    const TSet<FName>& Keys,
    const TFunction<ValueType(FName Key)>& Fn
) {
    EntryMap BuiltEntries;
    BuiltEntries.Reserve(Keys.Num());
    for (const FName& Key : Keys) {
        BuiltEntries.Add(Key, FCacheEntry{MakeShared<const ValueType>(Fn(Key)), INDEX_NONE});
    }
    return BuiltEntries;
}

template<typename T>
ECacheStrategy TVersionedCache<T>::ResolveEffectiveStrategy(const FCachePolicy& Policy, int32 RowCount) {
    if (Policy.Strategy != ECacheStrategy::Automatic) {
        return Policy.Strategy;
    }
    const int64 RowCount64 = static_cast<int64>(RowCount);
    if (RowCount64 >= Policy.LruMinRows) {
        return ECacheStrategy::Lru;
    }
    if (RowCount64 >= Policy.LazyMinRows) {
        return ECacheStrategy::Lazy;
    }
    return ECacheStrategy::Eager;
}

template<typename T>
const TCHAR* TVersionedCache<T>::StrategyToString(ECacheStrategy Strategy) noexcept {
    if (Strategy == ECacheStrategy::Eager) {
        return TEXT("Eager");
    }
    if (Strategy == ECacheStrategy::Lazy) {
        return TEXT("Lazy");
    }
    return TEXT("Lru");
}
