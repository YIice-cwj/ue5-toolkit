/**
 * @file FFastTagDictionary.cpp
 * @brief FName 到 64 位 Tag 索引的线程安全双向映射字典实现
 */

#include "Containers/FFastTagDictionary.h"

#include "Logging/GameCoreLog.h"
#include "Misc/ScopeRWLock.h"

/**
 * @brief 注册或查询指定标签名称的位索引（先读锁快速命中，未命中再升级写锁注册）
 * @param TagName 标签名称
 * @return 分配的位索引 [0, 63]，注册满或非法名称返回 INDEX_NONE
 */
int32 FFastTagDictionary::RegisterOrFindTag(FName TagName) {
    if (TagName.IsNone()) {
        return INDEX_NONE;
    }

    {
        FReadScopeLock ReadLock(RwLock);
        if (const int32* ExistingIndex = TagNameToIndexMap.Find(TagName)) {
            return *ExistingIndex;
        }
    }

    FWriteScopeLock WriteLock(RwLock);
    return RegisterOrFindTagUnderWriteLock(TagName);
}

/**
 * @brief 查询已知标签名称的位索引
 * @param TagName 标签名称
 * @return 索引值，未注册返回 INDEX_NONE
 */
int32 FFastTagDictionary::FindTagIndex(FName TagName) const {
    if (TagName.IsNone()) {
        return INDEX_NONE;
    }

    FReadScopeLock ReadLock(RwLock);
    if (const int32* FoundIndex = TagNameToIndexMap.Find(TagName)) {
        return *FoundIndex;
    }
    return INDEX_NONE;
}

/**
 * @brief 查询已知位索引对应的标签名称
 * @param BitIndex 索引值
 * @return 注册的名称，越界或未注册返回 NAME_None
 */
FName FFastTagDictionary::FindTagName(int32 BitIndex) const {
    FReadScopeLock ReadLock(RwLock);
    if (BitIndex >= 0 && BitIndex < RegisteredTagNames.Num()) {
        return RegisteredTagNames[BitIndex];
    }
    return NAME_None;
}

/**
 * @brief 批量将标签名称列表转换为位掩码（单次加锁批量处理，消除循环重复加解锁）
 * @param TagNames 标签名称视图
 * @param OutAllSucceeded 可选输出标志：若所有标签均合法且未超出 64 上限则置为 true，否则置为 false
 * @return 聚合位掩码
 */
FFastTagBitmask FFastTagDictionary::MakeMask(TConstArrayView<FName> TagNames, bool* OutAllSucceeded) {
    bool bAllFoundFast = false;
    FFastTagBitmask Mask = FindMask(TagNames, &bAllFoundFast);
    if (bAllFoundFast) {
        if (OutAllSucceeded != nullptr) {
            *OutAllSucceeded = true;
        }
        return Mask;
    }

    Mask = FFastTagBitmask();
    bool bAllSucceeded = true;
    {
        FWriteScopeLock WriteLock(RwLock);
        for (const FName& Name : TagNames) {
            const int32 Index = RegisterOrFindTagUnderWriteLock(Name);
            if (Index != INDEX_NONE) {
                Mask.AddTag(Index);
            } else {
                bAllSucceeded = false;
            }
        }
    }

    if (OutAllSucceeded != nullptr) {
        *OutAllSucceeded = bAllSucceeded;
    }
    return Mask;
}

/**
 * @brief 仅基于已注册标签构建位掩码（纯只读读锁查询，不会隐式注册未知标签）
 * @param TagNames 标签名称视图
 * @param OutAllFound 可选输出标志：若所有标签均非空且已注册则置为 true，否则置为 false
 * @return 已注册标签对应的聚合位掩码
 */
FFastTagBitmask FFastTagDictionary::FindMask(TConstArrayView<FName> TagNames, bool* OutAllFound) const {
    FFastTagBitmask Mask;
    bool bAllFound = true;

    FReadScopeLock ReadLock(RwLock);
    for (const FName& Name : TagNames) {
        if (Name.IsNone()) {
            bAllFound = false;
            continue;
        }
        if (const int32* FoundIndex = TagNameToIndexMap.Find(Name)) {
            Mask.AddTag(*FoundIndex);
        } else {
            bAllFound = false;
        }
    }

    if (OutAllFound != nullptr) {
        *OutAllFound = bAllFound;
    }
    return Mask;
}

/**
 * @brief 获取当前已注册的标签总数
 * @return 标签数量
 */
int32 FFastTagDictionary::Num() const {
    FReadScopeLock ReadLock(RwLock);
    return RegisteredTagNames.Num();
}

/**
 * @brief 重置清空所有注册信息
 */
void FFastTagDictionary::Reset() {
    FWriteScopeLock WriteLock(RwLock);
    GAMECORE_LOG(LogGameCoreContainers, Verbose, TEXT("【Containers】FFastTagDictionary 已重置（清理 %d 个已注册标签）。"), RegisteredTagNames.Num());
    RegisteredTagNames.Reset();
    TagNameToIndexMap.Reset();
}

/**
 * @brief 获取全局单例字典实例
 * @return 字典单例引用
 */
FFastTagDictionary& FFastTagDictionary::Get() {
    static FFastTagDictionary Instance;
    return Instance;
}

/**
 * @brief 在已持有写锁的前提下注册或查询指定标签名称的位索引
 * @param TagName 标签名称
 * @return 分配的位索引 [0, 63]，注册满或非法名称返回 INDEX_NONE
 */
int32 FFastTagDictionary::RegisterOrFindTagUnderWriteLock(FName TagName) {
    if (TagName.IsNone()) {
        return INDEX_NONE;
    }

    if (const int32* ExistingIndex = TagNameToIndexMap.Find(TagName)) {
        return *ExistingIndex;
    }

    if (RegisteredTagNames.Num() >= MaxTagCount) {
        GAMECORE_LOG(
            LogGameCoreContainers,
            Warning,
            TEXT("【Containers】FFastTagDictionary 注册标签失败：已达最大容量上限 (%d)，无法注册 '%s'。"),
            MaxTagCount,
            *TagName.ToString()
        );
        return INDEX_NONE;
    }

    const int32 NewIndex = RegisteredTagNames.Num();
    RegisteredTagNames.Add(TagName);
    TagNameToIndexMap.Add(TagName, NewIndex);
    GAMECORE_LOG(LogGameCoreContainers, Verbose, TEXT("【Containers】FFastTagDictionary 注册标签 '%s' -> 位索引 %d。"), *TagName.ToString(), NewIndex);
    return NewIndex;
}
