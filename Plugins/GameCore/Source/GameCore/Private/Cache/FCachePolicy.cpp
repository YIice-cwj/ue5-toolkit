/**
 * @file FCachePolicy.cpp
 * @brief 缓存策略解析实现（从 FConfigRegistry 读取域配置并解析生效策略）
 */

#include "Cache/FCachePolicy.h"

#include "Misc/StringBuilder.h"

#include "Config/FConfigRegistry.h"
#include "Logging/GameCoreLog.h"

namespace {

/**
 * @brief 栈上拼接缓存域配置键（格式：Cache.{Domain}.{Suffix}）
 * @param Domain 缓存域名称
 * @param Suffix 配置项后缀
 * @return 完整配置键名
 */
FName BuildCacheKey(const FName& Domain, const TCHAR* Suffix) {
    TStringBuilder<128> KeyBuilder;
    KeyBuilder.Append(TEXT("Cache."));
    Domain.AppendString(KeyBuilder);
    KeyBuilder.AppendChar(TEXT('.'));
    KeyBuilder.Append(Suffix);
    return FName(KeyBuilder.ToView());
}

/**
 * @brief 将字符串策略名称解析为 ECacheStrategy 枚举值
 * @param InStrategy 策略配置字符串
 * @return 解析后的策略枚举（未知字符串记录告警并回退为 Automatic）
 */
ECacheStrategy ParseStrategy(const FString& InStrategy) {
    if (InStrategy.Equals(TEXT("auto"), ESearchCase::IgnoreCase)
        || InStrategy.Equals(TEXT("automatic"), ESearchCase::IgnoreCase)) {
        return ECacheStrategy::Automatic;
    }
    if (InStrategy.Equals(TEXT("eager"), ESearchCase::IgnoreCase)) {
        return ECacheStrategy::Eager;
    }
    if (InStrategy.Equals(TEXT("lazy"), ESearchCase::IgnoreCase)) {
        return ECacheStrategy::Lazy;
    }
    if (InStrategy.Equals(TEXT("lru"), ESearchCase::IgnoreCase)) {
        return ECacheStrategy::Lru;
    }
    GAMECORE_LOG(
        LogGameCoreCache,
        Warning,
        TEXT("【缓存策略】无法识别的策略配置 [%s]，回退为 automatic。"),
        *InStrategy
    );
    return ECacheStrategy::Automatic;
}

}  // namespace

/**
 * @brief 从 FConfigRegistry 读取指定业务域的缓存策略配置
 * @param Domain 缓存业务域名称
 * @return 解析并完成边界钳制后的缓存策略实例
 */
FCachePolicy FCachePolicy::Resolve(const FName& Domain) {
    if (Domain.IsNone()) {
        ensureMsgf(false, TEXT("FCachePolicy::Resolve 收到无效的空域名 NAME_None，已返回默认缓存策略。"));
        GAMECORE_LOG(LogGameCoreCache, Warning, TEXT("【缓存策略】Resolve 收到空域名 NAME_None，已回退为默认策略。"));
        return FCachePolicy();
    }

    FConfigRegistry& Registry = FConfigRegistry::Get();
    FCachePolicy Policy;
    Policy.Strategy = ParseStrategy(Registry.GetConfig<FString>(BuildCacheKey(Domain, TEXT("Strategy")), TEXT("auto")));

    const int64 RawLazyMinRows = Registry.GetConfig<int64>(BuildCacheKey(Domain, TEXT("LazyMinRows")), MAX_int64);
    const int64 RawLruMinRows = Registry.GetConfig<int64>(BuildCacheKey(Domain, TEXT("LruMinRows")), MAX_int64);
    const int64 RawCapacity = Registry.GetConfig<int64>(BuildCacheKey(Domain, TEXT("LruCapacity")), DefaultLruCapacity);

    if (RawLazyMinRows < 0 || RawLruMinRows < 0) {
        GAMECORE_LOG(
            LogGameCoreCache,
            Warning,
            TEXT("【缓存策略】域 [%s] 存在负数行阈值 (LazyMinRows=%lld, LruMinRows=%lld)，已自动钳制为 >= 0。"),
            *Domain.ToString(),
            RawLazyMinRows,
            RawLruMinRows
        );
    }
    if (RawCapacity < MinLruCapacity || RawCapacity > MaxLruCapacity) {
        GAMECORE_LOG(
            LogGameCoreCache,
            Warning,
            TEXT("【缓存策略】域 [%s] 的 LruCapacity=%lld 超出有效区间 [%lld, %lld]，已自动钳制。"),
            *Domain.ToString(),
            RawCapacity,
            MinLruCapacity,
            MaxLruCapacity
        );
    }

    Policy.LazyMinRows = FMath::Max<int64>(0, RawLazyMinRows);
    Policy.LruMinRows = FMath::Max<int64>(0, RawLruMinRows);
    Policy.LruCapacity = FMath::Clamp(RawCapacity, MinLruCapacity, MaxLruCapacity);
    GAMECORE_LOG(
        LogGameCoreCache,
        Verbose,
        TEXT("【缓存策略】域 [%s] 策略解析完成：Strategy=%d，LazyMinRows=%lld，LruMinRows=%lld，LruCapacity=%lld"),
        *Domain.ToString(),
        static_cast<int32>(Policy.Strategy),
        Policy.LazyMinRows,
        Policy.LruMinRows,
        Policy.LruCapacity
    );
    return Policy;
}

/**
 * @brief 向全局 FConfigRegistry 幂等注册指定业务域的缓存策略默认键（Cache.{Domain}.*）
 * @param Domain 缓存业务域名称（NAME_None 时记录告警并忽略）
 */
void FCachePolicy::RegisterDomainDefaults(const FName& Domain) {
    if (Domain.IsNone()) {
        GAMECORE_LOG(LogGameCoreCache, Warning, TEXT("【缓存策略】注册缓存域默认键失败：域名为 NAME_None，已忽略。"));
        return;
    }
    FConfigRegistry& Registry = FConfigRegistry::Get();
    Registry.RegisterConfig<FString>(BuildCacheKey(Domain, TEXT("Strategy")), TEXT("auto"));
    Registry.RegisterConfig<int64>(BuildCacheKey(Domain, TEXT("LazyMinRows")), MAX_int64);
    Registry.RegisterConfig<int64>(BuildCacheKey(Domain, TEXT("LruMinRows")), MAX_int64);
    Registry.RegisterConfig<int64>(BuildCacheKey(Domain, TEXT("LruCapacity")), DefaultLruCapacity);
}
