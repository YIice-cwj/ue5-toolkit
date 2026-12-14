/**
 * @file FGameServiceLocator.cpp
 * @brief 纯 C++ 线程安全服务定位器实现
 */

#include "Service/FGameServiceLocator.h"

#include "Core/TWorldScopedRegistry.h"

namespace {

/**
 * @brief FGameServiceLocator 专用 PIE 世界隔离策略适配器
 */
struct FGameServiceLocatorWorldTraits {
    /**
     * @brief 新建世界服务定位器时无需继承全局服务映射
     * @param NewInstance 新建世界服务定位器
     * @param GlobalInstance 全局根服务定位器
     */
    static void OnWorldInstanceCreated(
        [[maybe_unused]] FGameServiceLocator& NewInstance,
        [[maybe_unused]] const FGameServiceLocator& GlobalInstance
    ) {
    }

    /**
     * @brief 回收世界服务定位器时显式清空全部已注册服务
     * @param RetiredInstance 待回收定位器实例
     */
    static void OnWorldInstanceRetired(FGameServiceLocator& RetiredInstance) {
        RetiredInstance.Reset();
    }

    /**
     * @brief 模块关停时显式清空全局根服务定位器
     * @param GlobalInstance 全局根服务定位器
     */
    static void OnGlobalShutdown(FGameServiceLocator& GlobalInstance) {
        GlobalInstance.Reset();
    }

    /**
     * @brief 记录 PIE 服务定位器创建日志
     * @param WorldName 世界名称
     */
    static void LogWorldCreated(const FString& WorldName) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】为世界 [%s] 创建独立 PIE 服务定位器。"), *WorldName);
    }

    /**
     * @brief 记录 PIE 服务定位器销毁回收日志
     * @param WorldName 世界名称
     */
    static void LogWorldDestroyed(const FString& WorldName) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】世界 [%s] 销毁，自动回收对应 PIE 隔离服务定位器。"), *WorldName);
    }

    /**
     * @brief 记录上下文不可用时回退至全局根定位器的追踪日志
     * @param WorldContextObject 调用方传入的上下文指针
     */
    static void LogWorldFallback(const UObject* WorldContextObject) {
        GAMECORE_LOG(
            LogGameCoreService,
            Verbose,
            TEXT("【服务定位器】上下文对象 [%s] 未关联活跃世界或世界正在销毁，回退至全局根服务定位器。"),
            *GetNameSafe(WorldContextObject)
        );
    }

    /**
     * @brief 记录模块关停清理数量日志
     * @param WorldCount 本次释放的世界隔离实例数量
     */
    static void LogShutdown(int32 WorldCount) {
        GAMECORE_LOG(
            LogGameCoreService,
            Verbose,
            TEXT("【服务定位器】模块卸载清理完成：释放世界定位器 %d 个。"),
            WorldCount
        );
    }
};

/**
 * @brief 获取进程级 PIE 世界服务定位器管理器单例
 * @return 管理器引用
 */
Game::Core::Private::TWorldScopedRegistry<FGameServiceLocator, FGameServiceLocatorWorldTraits>& GetWorldScopedServiceLocator() {
    static Game::Core::Private::TWorldScopedRegistry<FGameServiceLocator, FGameServiceLocatorWorldTraits> Manager;
    return Manager;
}

}  // namespace

/**
 * @brief 析构函数：在锁外安全释放全部服务实例
 */
FGameServiceLocator::~FGameServiceLocator() {
    Reset();
}

/**
 * @brief 查询具名服务是否已注册
 * @param ServiceName 具名服务标识
 * @return 已注册返回 true
 */
bool FGameServiceLocator::HasService(FName ServiceName) const {
    if (ServiceName.IsNone()) {
        return false;
    }
    FReadScopeLock ReadLock(Lock);
    return NamedServices.Contains(ServiceName);
}

/**
 * @brief 注销具名服务（被注销实例将在写锁外安全析构）
 * @param ServiceName 具名服务标识
 * @return 成功移除返回 true，未找到返回 false
 */
bool FGameServiceLocator::UnregisterService(FName ServiceName) {
    if (ServiceName.IsNone()) {
        return false;
    }
    FNamedServiceEntry RetiredEntry;
    bool bRemoved = false;
    {
        FWriteScopeLock WriteLock(Lock);
        bRemoved = NamedServices.RemoveAndCopyValue(ServiceName, RetiredEntry);
    }
    if (bRemoved) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】注销具名服务：服务名=[%s]。"), *ServiceName.ToString());
    }
    return bRemoved;
}

/**
 * @brief 清空重置所有服务（旧服务实例移出写锁外析构，供会话结束或单元测试清理）
 */
void FGameServiceLocator::Reset() {
    TMap<uint64, TSharedPtr<void, ESPMode::ThreadSafe>> RetiredTypeServices;
    TMap<FName, FNamedServiceEntry> RetiredNamedServices;
    {
        FWriteScopeLock WriteLock(Lock);
        RetiredTypeServices = MoveTemp(TypeServices);
        RetiredNamedServices = MoveTemp(NamedServices);
    }
    const int32 TotalCleared = RetiredTypeServices.Num() + RetiredNamedServices.Num();
    if (TotalCleared > 0) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】已重置清空 %d 个注册服务。"), TotalCleared);
    }
}

/**
 * @brief 获取当前注册的服务总数（类型服务 + 具名服务）
 * @return 服务数量
 */
int32 FGameServiceLocator::Num() const {
    FReadScopeLock ReadLock(Lock);
    return TypeServices.Num() + NamedServices.Num();
}

/**
 * @brief 查询当前是否未注册任何服务
 * @return 无服务返回 true
 */
bool FGameServiceLocator::IsEmpty() const {
    FReadScopeLock ReadLock(Lock);
    return TypeServices.IsEmpty() && NamedServices.IsEmpty();
}

/**
 * @brief 获取所有已注册的具名服务名称列表
 * @param OutNames 接收具名服务名称的输出数组
 * @return 具名服务数量
 */
int32 FGameServiceLocator::GetNamedServiceNames(TArray<FName>& OutNames) const {
    FReadScopeLock ReadLock(Lock);
    NamedServices.GenerateKeyArray(OutNames);
    return OutNames.Num();
}

/**
 * @brief 仅当当前已注册的具名服务类型指纹与实例均与期望匹配时执行注销
 * @param ServiceName 具名服务标识
 * @param ExpectedTypeId 期望的抽象接口类型指纹
 * @param ExpectedInstance 期望匹配的服务实例弱引用
 * @return 匹配并成功注销返回 true
 */
bool FGameServiceLocator::UnregisterServiceIfMatches(
    FName ServiceName,
    uint64 ExpectedTypeId,
    const TWeakPtr<void, ESPMode::ThreadSafe>& ExpectedInstance
) {
    if (ServiceName.IsNone()) {
        return false;
    }
    const TSharedPtr<void, ESPMode::ThreadSafe> Expected = ExpectedInstance.Pin();
    if (!Expected.IsValid()) {
        return false;
    }
    FNamedServiceEntry RetiredEntry;
    bool bRemoved = false;
    {
        FWriteScopeLock WriteLock(Lock);
        const FSetElementId FoundId = NamedServices.FindId(ServiceName);
        if (FoundId.IsValidId()) {
            FNamedServiceEntry& Current = NamedServices.Get(FoundId).Value;
            if (Current.TypeId == ExpectedTypeId && Current.Instance.Get() == Expected.Get()) {
                RetiredEntry = MoveTemp(Current);
                NamedServices.Remove(FoundId);
                bRemoved = true;
            }
        }
    }
    if (bRemoved) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】按实例匹配注销具名服务：服务名=[%s]。"), *ServiceName.ToString());
    }
    return bRemoved;
}

/**
 * @brief 获取服务定位器共享引用（支持 World 上下文隔离）
 * @param WorldContextObject 关联的世界上下文对象（为空或对应世界正在销毁时返回全局根定位器）
 * @return 服务定位器共享引用
 */
TSharedRef<FGameServiceLocator> FGameServiceLocator::GetShared(const UObject* WorldContextObject) {
    return GetWorldScopedServiceLocator().GetShared(WorldContextObject);
}

/**
 * @brief 获取全局或世界隔离的服务定位器引用
 * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根定位器）
 * @return 服务定位器引用
 */
FGameServiceLocator& FGameServiceLocator::Get(const UObject* WorldContextObject) {
    return *GetShared(WorldContextObject);
}

/**
 * @brief 模块启动时在主线程初始化世界销毁清理委托
 */
void FGameServiceLocator::InitializeWorldCleanup() {
    GetWorldScopedServiceLocator().InitializeWorldCleanup();
}

#if WITH_AUTOMATION_TESTS
/**
 * @brief 清空所有已缓存的 World 隔离服务定位器（专供自动化测试清理）
 */
void FGameServiceLocator::ClearWorldLocatorsForTesting() {
    GetWorldScopedServiceLocator().ClearWorldInstancesForTesting();
}
#endif

/**
 * @brief 模块卸载清理：解绑世界销毁全局委托、释放全部 World 定位器并重置全局根定位器
 */
void FGameServiceLocator::Shutdown() {
    GetWorldScopedServiceLocator().Shutdown();
}
