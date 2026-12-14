/**
 * @file FCachePolicy.h
 * @brief 缓存策略枚举与域策略解析配置（单一职责 · 负责策略枚举与基于 FConfigRegistry 的策略解析）
 */

#pragma once

#include "CoreMinimal.h"

/**
 * @brief 缓存生效策略枚举
 */
enum class ECacheStrategy : uint8 {
    /**
     * @brief 自动判定策略（根据实际数据总行数与阈值动态选择 Eager、Lazy 或 LRU）
     */
    Automatic,

    /**
     * @brief 全量预热构建（在初始化或热重载时一次性加载并持有全部条目的只读快照）
     */
    Eager,

    /**
     * @brief 惰性按需构建（初次访问未命中时单条构建，命中后常驻内存，适合超大静态表）
     */
    Lazy,

    /**
     * @brief LRU 限长淘汰（维持固定容量上限，超出后自动淘汰最久未访问条目，适合冷热不均的数据集）
     */
    Lru,
};

/**
 * @brief 域缓存策略配置（从 FConfigRegistry 按命名约定键解析）
 */
struct GAMECORE_API FCachePolicy {
public:
    static constexpr int64 MinLruCapacity = 1;
    static constexpr int64 MaxLruCapacity = 1000000;
    static constexpr int64 DefaultLruCapacity = 10000;

    /**
     * @brief 获取经安全区间 [MinLruCapacity, MaxLruCapacity] 钳制后的 32 位 LRU 容量
     * @return 安全的 32 位正整数容量
     */
    [[nodiscard]] int32 GetClampedLruCapacity() const noexcept {
        return static_cast<int32>(FMath::Clamp(LruCapacity, MinLruCapacity, MaxLruCapacity));
    }

    /**
     * @brief 默认相等比较运算符（C++20 原生支持）
     * @param Other 待比较的策略实例
     * @return 字段全部相等返回 true
     */
    bool operator==(const FCachePolicy& Other) const = default;

    /**
     * @brief 从 FConfigRegistry 按命名约定键解析指定域的缓存策略（自动钳制负阈值与容量至安全区间）
     * @param Domain 缓存业务域名称（对应配置键前缀 Cache.{Domain}.）
     * @return 解析后的域策略配置实例；若对应配置键未注册则按默认配置返回，若域名为空则触发 ensureMsgf 并回退为默认配置
     */
    [[nodiscard]] static FCachePolicy Resolve(const FName& Domain);

    /**
     * @brief 向全局 FConfigRegistry 幂等注册指定业务域的缓存策略默认键（Cache.{Domain}.*）
     * @param Domain 缓存业务域名称（NAME_None 时记录告警并忽略）
     */
    static void RegisterDomainDefaults(const FName& Domain);

    /**
     * @brief 生效策略（配置为 Automatic 时，将在 Rebuild 阶段根据总行数与阈值动态判定）
     */
    ECacheStrategy Strategy = ECacheStrategy::Automatic;

    /**
     * @brief Automatic 策略判定阈值：行数大于等于该值时启用 Lazy 惰性构建
     */
    int64 LazyMinRows = MAX_int64;

    /**
     * @brief Automatic 策略判定阈值：行数大于等于该值时启用 LRU 策略（优先级高于 Lazy）
     */
    int64 LruMinRows = MAX_int64;

    /**
     * @brief LRU 策略的缓存条目容量上限（条目数超过此值时自动触发淘汰最久未访问节点）
     */
    int64 LruCapacity = DefaultLruCapacity;
};
