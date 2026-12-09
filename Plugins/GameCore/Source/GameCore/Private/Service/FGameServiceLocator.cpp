/**
 * @file FGameServiceLocator.cpp
 * @brief 纯 C++ 线程安全服务定位器实现
 */

#include "Service/FGameServiceLocator.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "UObject/ObjectKey.h"

namespace {

FRWLock GWorldLocatorLock;
TMap<FObjectKey, TSharedRef<FGameServiceLocator>> GWorldLocators;
FDelegateHandle GLocatorWorldDestroyHandle;

/**
 * @brief 获取进程级全局根服务定位器共享引用
 * @return 全局根定位器共享引用
 */
TSharedRef<FGameServiceLocator> GetGlobalLocatorShared() {
    static TSharedRef<FGameServiceLocator> GlobalInstance = MakeShared<FGameServiceLocator>();
    return GlobalInstance;
}

/**
 * @brief 确保世界销毁清理委托已在主线程注册（幂等安全）
 */
void EnsureLocatorWorldDestroyDelegateLocked() {
    if (!GLocatorWorldDestroyHandle.IsValid() && IsInGameThread()) {
        GLocatorWorldDestroyHandle = FWorldDelegates::OnPreWorldFinishDestroy.AddLambda([](UWorld* DyingWorld) {
            TSharedPtr<FGameServiceLocator> RetiredLocator;
            {
                FWriteScopeLock CleanupLock(GWorldLocatorLock);
                if (TSharedRef<FGameServiceLocator>* Found = GWorldLocators.Find(FObjectKey(DyingWorld))) {
                    RetiredLocator = *Found;
                    GWorldLocators.Remove(FObjectKey(DyingWorld));
                }
            }
            if (RetiredLocator.IsValid()) {
                RetiredLocator->Reset();
                GAMECORE_LOG(LogGameCore, Verbose, TEXT("【服务定位器】世界销毁自动回收对应 PIE 隔离服务定位器。"));
            }
        });
    }
}

}  // namespace

/**
 * @brief 析构函数：在锁外安全释放全部服务实例
 */
FGameServiceLocator::~FGameServiceLocator() {
    Reset();
}

/**
 * @brief 获取服务定位器共享指针（支持 World 上下文隔离）
 * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根定位器）
 * @return 服务定位器强引用共享指针
 */
TSharedPtr<FGameServiceLocator> FGameServiceLocator::GetShared(const UObject* WorldContextObject) {
    if (WorldContextObject == nullptr) {
        return GetGlobalLocatorShared();
    }

    const UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
    if (World == nullptr) {
        return GetGlobalLocatorShared();
    }

    const FObjectKey WorldKey(World);
    {
        FReadScopeLock ReadLock(GWorldLocatorLock);
        if (const TSharedRef<FGameServiceLocator>* Found = GWorldLocators.Find(WorldKey)) {
            return *Found;
        }
    }

    const TSharedRef<FGameServiceLocator> NewLocator = MakeShared<FGameServiceLocator>();
    {
        FWriteScopeLock WriteLock(GWorldLocatorLock);
        if (const TSharedRef<FGameServiceLocator>* Found = GWorldLocators.Find(WorldKey)) {
            return *Found;
        }
        EnsureLocatorWorldDestroyDelegateLocked();
        GWorldLocators.Add(WorldKey, NewLocator);
    }

    GAMECORE_LOG(LogGameCore, Verbose, TEXT("【服务定位器】为世界 [%s] 创建独立 PIE 服务定位器。"), *World->GetName());
    return NewLocator;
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
    FWriteScopeLock WriteLock(GWorldLocatorLock);
    EnsureLocatorWorldDestroyDelegateLocked();
}

#if WITH_AUTOMATION_TESTS
/**
 * @brief 清空所有已缓存的 World 隔离服务定位器（专供自动化测试清理）
 */
void FGameServiceLocator::ClearWorldLocatorsForTesting() {
    TMap<FObjectKey, TSharedRef<FGameServiceLocator>> RetiredLocators;
    {
        FWriteScopeLock WriteLock(GWorldLocatorLock);
        RetiredLocators = MoveTemp(GWorldLocators);
        GWorldLocators.Empty();
    }
}
#endif

/**
 * @brief 模块卸载清理：解绑世界销毁全局委托、释放全部 World 定位器并重置全局根定位器
 */
void FGameServiceLocator::Shutdown() {
    FDelegateHandle HandleToRemove;
    TMap<FObjectKey, TSharedRef<FGameServiceLocator>> RetiredLocators;
    {
        FWriteScopeLock WriteLock(GWorldLocatorLock);
        HandleToRemove = GLocatorWorldDestroyHandle;
        GLocatorWorldDestroyHandle.Reset();
        RetiredLocators = MoveTemp(GWorldLocators);
        GWorldLocators.Empty();
    }
    if (HandleToRemove.IsValid()) {
        FWorldDelegates::OnPreWorldFinishDestroy.Remove(HandleToRemove);
    }
    GetGlobalLocatorShared()->Reset();
    GAMECORE_LOG(
        LogGameCore,
        Verbose,
        TEXT("【服务定位器】模块卸载清理完成：释放世界定位器 %d 个。"),
        RetiredLocators.Num()
    );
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
        GAMECORE_LOG(LogGameCore, Verbose, TEXT("【服务定位器】注销具名服务：服务名=[%s]。"), *ServiceName.ToString());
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
        TypeServices.Reset();
        NamedServices.Reset();
    }
    const int32 TotalCleared = RetiredTypeServices.Num() + RetiredNamedServices.Num();
    if (TotalCleared > 0) {
        GAMECORE_LOG(LogGameCore, Verbose, TEXT("【服务定位器】已重置清空 %d 个注册服务。"), TotalCleared);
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
