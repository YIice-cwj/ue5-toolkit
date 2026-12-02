/**
 * @file FStaticDataCache.h
 * @brief 静态数据快照缓存容器类
 */
#pragma once

#include "CoreMinimal.h"

#include "Cache/FVersionedCache.h"
#include "Generated/Data/StaticData/StaticDataTypes.h"

/**
 * @brief 各域聚合缓存容器（挂接于 FStaticDataSnapshot，随不可变快照生命周期）
 */
class GAMEDATASAMPLES_API FStaticDataCache {
public:
    FStaticDataCache() = default;
    ~FStaticDataCache() = default;
    FStaticDataCache(const FStaticDataCache&) = delete;
    FStaticDataCache& operator=(const FStaticDataCache&) = delete;
    FStaticDataCache(FStaticDataCache&&) = delete;
    FStaticDataCache& operator=(FStaticDataCache&&) = delete;

    /**
     * @brief 获取 Item 域聚合缓存（可变访问，供暂存构建阶段 Rebuild 使用）
     * @return 可变缓存引用
     */
    [[nodiscard]] FVersionedCache<FItemCompositeData>& ItemComposites();

    /**
     * @brief 获取 Item 域聚合缓存（只读访问，const 快照仅允许查找 FindShared）
     * @return 只读缓存常引用
     */
    [[nodiscard]] const FVersionedCache<FItemCompositeData>& ItemComposites() const;

    /**
     * @brief 获取 Shop 域聚合缓存（可变访问，供暂存构建阶段 Rebuild 使用）
     * @return 可变缓存引用
     */
    [[nodiscard]] FVersionedCache<FShopCompositeData>& ShopComposites();

    /**
     * @brief 获取 Shop 域聚合缓存（只读访问，const 快照仅允许查找 FindShared）
     * @return 只读缓存常引用
     */
    [[nodiscard]] const FVersionedCache<FShopCompositeData>& ShopComposites() const;

private:
    /**
     * @brief Item 域聚合缓存
     */
    FVersionedCache<FItemCompositeData> ItemCompositesCache{FName(TEXT("Item"))};
    /**
     * @brief Shop 域聚合缓存
     */
    FVersionedCache<FShopCompositeData> ShopCompositesCache{FName(TEXT("Shop"))};
};
