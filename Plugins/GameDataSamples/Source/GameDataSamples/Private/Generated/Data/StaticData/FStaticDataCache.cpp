/**
 * @file FStaticDataCache.cpp
 * @brief 静态数据快照缓存容器类实现
 */
#include "Generated/Data/StaticData/FStaticDataCache.h"

/**
 * @brief 获取 Item 域聚合缓存（可变访问）
 * @return 可变缓存引用
 */
FVersionedCache<FItemCompositeData>& FStaticDataCache::ItemComposites() {
    return ItemCompositesCache;
}

/**
 * @brief 获取 Item 域聚合缓存（只读访问）
 * @return 只读缓存常引用
 */
const FVersionedCache<FItemCompositeData>& FStaticDataCache::ItemComposites() const {
    return ItemCompositesCache;
}

/**
 * @brief 获取 Shop 域聚合缓存（可变访问）
 * @return 可变缓存引用
 */
FVersionedCache<FShopCompositeData>& FStaticDataCache::ShopComposites() {
    return ShopCompositesCache;
}

/**
 * @brief 获取 Shop 域聚合缓存（只读访问）
 * @return 只读缓存常引用
 */
const FVersionedCache<FShopCompositeData>& FStaticDataCache::ShopComposites() const {
    return ShopCompositesCache;
}
