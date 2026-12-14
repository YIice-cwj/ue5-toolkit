/**
 * @file FListenerHub.cpp
 * @brief 中央监听总线非模板实现（含 PIE 世界隔离管理，模板成员实现在 FListenerHub.h）
 */

#include "Listener/FListenerHub.h"

#include "Core/TWorldScopedRegistry.h"

namespace {

/**
 * @brief FListenerHub 专用 PIE 世界隔离策略适配器
 */
struct FListenerHubWorldTraits {
    /**
     * @brief 新建世界监听总线时无需继承全局监听通道
     * @param NewInstance 新建世界监听总线
     * @param GlobalInstance 全局根监听总线
     */
    static void OnWorldInstanceCreated(
        [[maybe_unused]] FListenerHub& NewInstance,
        [[maybe_unused]] const FListenerHub& GlobalInstance
    ) {
    }

    /**
     * @brief 回收世界监听总线时显式清空全部事件通道
     * @param RetiredInstance 待回收总线实例
     */
    static void OnWorldInstanceRetired(FListenerHub& RetiredInstance) {
        RetiredInstance.Reset();
    }

    /**
     * @brief 模块关停时显式清空全局根监听总线
     * @param GlobalInstance 全局根监听总线
     */
    static void OnGlobalShutdown(FListenerHub& GlobalInstance) {
        GlobalInstance.Reset();
    }

    /**
     * @brief 记录 PIE 监听总线创建日志
     * @param WorldName 世界名称
     */
    static void LogWorldCreated(const FString& WorldName) {
        GAMECORE_LOG(LogGameCoreListener, Verbose, TEXT("【事件总线】为世界 [%s] 创建独立 PIE 监听总线。"), *WorldName);
    }

    /**
     * @brief 记录 PIE 监听总线销毁回收日志
     * @param WorldName 世界名称
     */
    static void LogWorldDestroyed(const FString& WorldName) {
        GAMECORE_LOG(LogGameCoreListener, Verbose, TEXT("【事件总线】世界 [%s] 销毁，自动回收对应 PIE 隔离监听总线。"), *WorldName);
    }

    /**
     * @brief 记录上下文不可用时回退至全局根总线的追踪日志
     * @param WorldContextObject 调用方传入的上下文指针
     */
    static void LogWorldFallback(const UObject* WorldContextObject) {
        GAMECORE_LOG(
            LogGameCoreListener,
            Verbose,
            TEXT("【事件总线】上下文对象 [%s] 未关联活跃世界或世界正在销毁，回退至全局根监听总线。"),
            *GetNameSafe(WorldContextObject)
        );
    }

    /**
     * @brief 记录模块关停清理数量日志
     * @param WorldCount 本次释放的世界隔离实例数量
     */
    static void LogShutdown(int32 WorldCount) {
        GAMECORE_LOG(
            LogGameCoreListener,
            Verbose,
            TEXT("【事件总线】模块卸载清理完成：释放世界监听总线 %d 个。"),
            WorldCount
        );
    }
};

/**
 * @brief 获取进程级 PIE 世界监听总线管理器单例
 * @return 管理器引用
 */
Game::Core::Private::TWorldScopedRegistry<FListenerHub, FListenerHubWorldTraits>& GetWorldScopedListenerHub() {
    static Game::Core::Private::TWorldScopedRegistry<FListenerHub, FListenerHubWorldTraits> Manager;
    return Manager;
}

}  // namespace

/**
 * @brief 尝试回收已空事件通道（写锁下二次校验是否为空，锁外释放通道对象）
 * @param EventName 事件名
 * @param TargetEvent 触发回收检查的事件指针
 */
void FListenerHub::FHubState::TryPruneEmptyEvent(const FName& EventName, const FEventBase* TargetEvent) {
    TSharedPtr<FEventBase> RetiredEvent;
    {
        FWriteScopeLock WriteLock(EventsLock);
        const FSetElementId FoundId = Events.FindId(EventName);
        if (FoundId.IsValidId()) {
            const TSharedRef<FEventBase>& Existing = Events.Get(FoundId).Value;
            if (&Existing.Get() == TargetEvent && Existing->NumListeners() == 0) {
                RetiredEvent = Existing;
                Events.Remove(FoundId);
            }
        }
    }
    if (RetiredEvent.IsValid()) {
        GAMECORE_LOG(LogGameCoreListener, Verbose, TEXT("【事件总线】自动回收已空事件通道：事件名=[%s]。"), *EventName.ToString());
    }
}

/**
 * @brief 清空重置所有已注册事件通道并在锁外析构回调
 */
void FListenerHub::FHubState::Reset() {
    TMap<FName, TSharedRef<FEventBase>> RetiredEvents;
    {
        FWriteScopeLock WriteLock(EventsLock);
        RetiredEvents = MoveTemp(Events);
    }
    for (const TPair<FName, TSharedRef<FEventBase>>& Pair : RetiredEvents) {
        Pair.Value->ResetAll();
    }
    if (!RetiredEvents.IsEmpty()) {
        GAMECORE_LOG(LogGameCoreListener, Verbose, TEXT("【事件总线】已清空全部 %d 个事件通道及订阅。"), RetiredEvents.Num());
    }
}

/**
 * @brief 构造监听总线并初始化独立共享事件状态
 */
FListenerHub::FListenerHub()
    : HubState(MakeShared<FHubState>()) {
}

/**
 * @brief 析构函数：清空并失活所有残留事件通道与订阅
 */
FListenerHub::~FListenerHub() {
    Reset();
}

/**
 * @brief 清空重置所有已注册事件与监听器（先在锁外清空并释放全部通道，防止回调析构重入自死锁）
 */
void FListenerHub::Reset() {
    HubState->Reset();
}

/**
 * @brief 获取当前已注册的事件通道总数
 * @return 活跃事件通道数量
 */
int32 FListenerHub::Num() const {
    FReadScopeLock ReadLock(HubState->EventsLock);
    return HubState->Events.Num();
}

/**
 * @brief 检查总线中是否没有任何已注册事件通道
 * @return 为空返回 true
 */
bool FListenerHub::IsEmpty() const {
    FReadScopeLock ReadLock(HubState->EventsLock);
    return HubState->Events.IsEmpty();
}

/**
 * @brief 检查指定名称的事件通道是否已存在
 * @param EventName 事件名
 * @return 存在返回 true
 */
bool FListenerHub::Contains(const FName& EventName) const {
    if (EventName.IsNone()) {
        return false;
    }
    FReadScopeLock ReadLock(HubState->EventsLock);
    return HubState->Events.Contains(EventName);
}

/**
 * @brief 检查指定事件通道当前是否有活跃监听者（供发射端在打包昂贵载荷前做短路优化）
 * @param EventName 事件名
 * @return 存在且有活跃监听者返回 true
 */
bool FListenerHub::HasListeners(const FName& EventName) const {
    return NumListeners(EventName) > 0;
}

/**
 * @brief 获取指定事件通道的当前活跃监听者数量
 * @param EventName 事件名
 * @return 活跃监听者数量；通道不存在返回 0
 */
int32 FListenerHub::NumListeners(const FName& EventName) const {
    if (EventName.IsNone()) {
        return 0;
    }
    TSharedPtr<FEventBase> FoundEvent;
    {
        FReadScopeLock ReadLock(HubState->EventsLock);
        if (const TSharedRef<FEventBase>* Found = HubState->Events.Find(EventName)) {
            FoundEvent = *Found;
        }
    }
    return FoundEvent.IsValid() ? FoundEvent->NumListeners() : 0;
}

/**
 * @brief 获取监听总线共享引用（支持 World 上下文隔离）
 * @param WorldContextObject 关联的世界上下文对象（为空或对应世界正在销毁时返回全局根总线）
 * @return 监听总线共享引用
 */
TSharedRef<FListenerHub> FListenerHub::GetShared(const UObject* WorldContextObject) {
    return GetWorldScopedListenerHub().GetShared(WorldContextObject);
}

/**
 * @brief 获取全局或世界隔离的监听总线引用
 * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根总线）
 * @return 监听总线引用
 */
FListenerHub& FListenerHub::Get(const UObject* WorldContextObject) {
    return *GetShared(WorldContextObject);
}

/**
 * @brief 模块启动时在主线程初始化世界销毁清理委托
 */
void FListenerHub::InitializeWorldCleanup() {
    GetWorldScopedListenerHub().InitializeWorldCleanup();
}

#if WITH_AUTOMATION_TESTS
/**
 * @brief 清空所有已缓存的 World 隔离监听总线（专供自动化测试清理）
 */
void FListenerHub::ClearWorldHubsForTesting() {
    GetWorldScopedListenerHub().ClearWorldInstancesForTesting();
}
#endif

/**
 * @brief 模块卸载清理：解绑世界销毁全局委托、重置并释放全部 World 总线及全局根总线
 */
void FListenerHub::Shutdown() {
    GetWorldScopedListenerHub().Shutdown();
}
