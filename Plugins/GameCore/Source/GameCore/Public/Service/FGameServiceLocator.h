/**
 * @file FGameServiceLocator.h
 * @brief 纯 C++ 线程安全的轻量服务定位与依赖注入容器（零 RTTI，支持 PIE 世界上下文隔离）
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"
#include "Templates/SharedPointer.h"

#include "Logging/GameCoreLog.h"
#include "Types/FGameTypeFingerprint.h"

class UObject;

template <typename TInterface>
class FScopedServiceRegistration;

/**
 * @brief 纯 C++ 线程安全服务定位器（支持全局根定位器与基于 WorldContextObject 的 PIE 隔离实例）
 */
class GAMECORE_API FGameServiceLocator {
    template <typename>
    friend class FScopedServiceRegistration;

private:
    struct FNamedServiceEntry {
        uint64 TypeId = 0ULL;
        TSharedPtr<void, ESPMode::ThreadSafe> Instance;
    };

public:
    FGameServiceLocator() = default;
    ~FGameServiceLocator();

    FGameServiceLocator(const FGameServiceLocator&) = delete;
    FGameServiceLocator& operator=(const FGameServiceLocator&) = delete;
    FGameServiceLocator(FGameServiceLocator&&) = delete;
    FGameServiceLocator& operator=(FGameServiceLocator&&) = delete;

    /**
     * @brief 注册基于抽象接口类型或指定服务名的单例服务（被覆盖的旧实例将在写锁外安全析构）
     * @tparam TInterface 抽象接口类型
     * @param ServiceInstance 服务实现实例的线程安全共享引用
     * @param ServiceName 可选具名服务标识（为 NAME_None 时注册为类型单例服务）
     */
    template <typename TInterface>
    void RegisterService(
        TSharedRef<TInterface, ESPMode::ThreadSafe> ServiceInstance,
        FName ServiceName = NAME_None
    );

    /**
     * @brief 获取已注册的类型单例或具名服务（具名服务严格校验类型指纹）
     * @tparam TInterface 抽象接口类型
     * @param ServiceName 可选具名服务标识（为 NAME_None 时按类型解析）
     * @return 存在且类型匹配返回共享指针，未注册或类型不匹配返回 nullptr
     */
    template <typename TInterface>
    [[nodiscard]] TSharedPtr<TInterface, ESPMode::ThreadSafe> Resolve(FName ServiceName = NAME_None) const;

    /**
     * @brief 获取已注册的强引用服务（未注册或类型不匹配时触发断言，适用于系统关键依赖）
     * @tparam TInterface 抽象接口类型
     * @param ServiceName 可选具名服务标识
     * @return 线程安全共享引用
     */
    template <typename TInterface>
    [[nodiscard]] TSharedRef<TInterface, ESPMode::ThreadSafe> ResolveRequired(FName ServiceName = NAME_None) const;

    /**
     * @brief 查询类型单例服务或指定名称且匹配接口类型指纹的具名服务是否已注册
     * @tparam TInterface 抽象接口类型
     * @param ServiceName 可选具名服务标识（为 NAME_None 时按接口类型查询类型单例服务）
     * @return 存在且类型匹配返回 true
     */
    template <typename TInterface>
    [[nodiscard]] bool HasService(FName ServiceName = NAME_None) const;

    /**
     * @brief 查询具名服务是否已注册（不校验具体接口类型）
     * @param ServiceName 具名服务标识
     * @return 已注册返回 true
     */
    [[nodiscard]] bool HasService(FName ServiceName) const;

    /**
     * @brief 注销类型单例服务（被注销实例将在写锁外安全析构）
     * @tparam TInterface 抽象接口类型
     * @return 成功移除返回 true，未找到返回 false
     */
    template <typename TInterface>
    bool UnregisterService();

    /**
     * @brief 注销具名服务（被注销实例将在写锁外安全析构）
     * @param ServiceName 具名服务标识
     * @return 成功移除返回 true，未找到返回 false
     */
    bool UnregisterService(FName ServiceName);

    /**
     * @brief 清空重置所有服务（旧服务实例移出写锁外析构，供会话结束或单元测试清理）
     */
    void Reset();

    /**
     * @brief 获取当前注册的服务总数（类型服务 + 具名服务）
     * @return 服务数量
     */
    [[nodiscard]] int32 Num() const;

    /**
     * @brief 查询当前是否未注册任何服务
     * @return 无服务返回 true
     */
    [[nodiscard]] bool IsEmpty() const;

    /**
     * @brief 获取所有已注册的具名服务名称列表
     * @param OutNames 接收具名服务名称的输出数组
     * @return 具名服务数量
     */
    int32 GetNamedServiceNames(TArray<FName>& OutNames) const;

private:
    /**
     * @brief 仅当当前已注册的类型单例实例仍与 ExpectedInstance 一致时执行注销（专供 FScopedServiceRegistration 调用）
     * @tparam TInterface 抽象接口类型
     * @param ExpectedInstance 期望匹配的服务实例弱引用
     * @return 匹配并成功注销返回 true
     */
    template <typename TInterface>
    bool UnregisterServiceIfMatches(const TWeakPtr<void, ESPMode::ThreadSafe>& ExpectedInstance);

    /**
     * @brief 仅当当前已注册的具名服务类型指纹与实例均与期望匹配时执行注销（专供 FScopedServiceRegistration 调用）
     * @param ServiceName 具名服务标识
     * @param ExpectedTypeId 期望的抽象接口类型指纹
     * @param ExpectedInstance 期望匹配的服务实例弱引用
     * @return 匹配并成功注销返回 true
     */
    bool UnregisterServiceIfMatches(
        FName ServiceName,
        uint64 ExpectedTypeId,
        const TWeakPtr<void, ESPMode::ThreadSafe>& ExpectedInstance
    );

public:
    /**
     * @brief 获取服务定位器共享引用（支持 World 上下文隔离；推荐跨帧持有使用）
     * @param WorldContextObject 关联的世界上下文对象（为空或对应世界正在销毁时返回全局根定位器）
     * @return 服务定位器共享引用
     */
    [[nodiscard]] static TSharedRef<FGameServiceLocator> GetShared(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 获取全局或世界隔离的服务定位器引用
     * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根定位器）
     * @return 服务定位器引用
     * @warning 返回裸引用随 World 销毁可能失效，仅限当前调用栈临时使用，持久持有请用 GetShared()。
     */
    [[nodiscard]] static FGameServiceLocator& Get(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 模块启动时在主线程初始化世界销毁清理委托
     */
    static void InitializeWorldCleanup();

#if WITH_AUTOMATION_TESTS
    /**
     * @brief 清空所有已缓存的 World 隔离服务定位器（专供自动化测试清理）
     */
    static void ClearWorldLocatorsForTesting();
#endif

    /**
     * @brief 模块卸载清理：解绑世界销毁全局委托、释放全部 World 定位器并重置全局根定位器
     */
    static void Shutdown();

private:
    mutable FRWLock Lock;
    TMap<uint64, TSharedPtr<void, ESPMode::ThreadSafe>> TypeServices;
    TMap<FName, FNamedServiceEntry> NamedServices;
};

template <typename TInterface>
void FGameServiceLocator::RegisterService(
    TSharedRef<TInterface, ESPMode::ThreadSafe> ServiceInstance,
    FName ServiceName
) {
    const TSharedPtr<TInterface, ESPMode::ThreadSafe> InterfacePtr(MoveTemp(ServiceInstance));
    TSharedPtr<void, ESPMode::ThreadSafe> VoidPtr = StaticCastSharedPtr<void>(InterfacePtr);
    const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
    TSharedPtr<void, ESPMode::ThreadSafe> RetiredInstance;
    bool bOverwrote = false;

    {
        FWriteScopeLock WriteLock(Lock);
        if (ServiceName.IsNone()) {
            if (TSharedPtr<void, ESPMode::ThreadSafe>* Existing = TypeServices.Find(ServiceId)) {
                RetiredInstance = MoveTemp(*Existing);
                *Existing = MoveTemp(VoidPtr);
                bOverwrote = true;
            } else {
                TypeServices.Add(ServiceId, MoveTemp(VoidPtr));
            }
        } else {
            if (FNamedServiceEntry* Existing = NamedServices.Find(ServiceName)) {
                RetiredInstance = MoveTemp(Existing->Instance);
                Existing->TypeId = ServiceId;
                Existing->Instance = MoveTemp(VoidPtr);
                bOverwrote = true;
            } else {
                NamedServices.Add(ServiceName, FNamedServiceEntry{ServiceId, MoveTemp(VoidPtr)});
            }
        }
    }

    if (bOverwrote) {
        GAMECORE_LOG(
            LogGameCoreService,
            Warning,
            TEXT("【服务定位器】覆盖已注册服务：服务名=[%s]，类型指纹=%llu。"),
            *ServiceName.ToString(),
            ServiceId
        );
    } else {
        GAMECORE_LOG(
            LogGameCoreService,
            Verbose,
            TEXT("【服务定位器】注册服务：服务名=[%s]，类型指纹=%llu。"),
            *ServiceName.ToString(),
            ServiceId
        );
    }
}

template <typename TInterface>
TSharedPtr<TInterface, ESPMode::ThreadSafe> FGameServiceLocator::Resolve(FName ServiceName) const {
    const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
    bool bHasNamedEntry = false;
    uint64 ActualTypeId = 0;
    {
        FReadScopeLock ReadLock(Lock);
        if (ServiceName.IsNone()) {
            if (const TSharedPtr<void, ESPMode::ThreadSafe>* Found = TypeServices.Find(ServiceId)) {
                return StaticCastSharedPtr<TInterface>(*Found);
            }
        } else if (const FNamedServiceEntry* Found = NamedServices.Find(ServiceName)) {
            bHasNamedEntry = true;
            ActualTypeId = Found->TypeId;
            if (ActualTypeId == ServiceId) {
                return StaticCastSharedPtr<TInterface>(Found->Instance);
            }
        }
    }

    if (ServiceName.IsNone()) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】未找到类型服务：指纹=%llu。"), ServiceId);
    } else if (!bHasNamedEntry) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】未找到具名服务：服务名=[%s]。"), *ServiceName.ToString());
    } else {
        GAMECORE_LOG_THROTTLE(
            LogGameCoreService,
            Warning,
            1.0,
            TEXT("【服务定位器】具名服务 [%s] 类型指纹不匹配：期望指纹=%llu，实际指纹=%llu。"),
            *ServiceName.ToString(),
            ServiceId,
            ActualTypeId
        );
    }
    return nullptr;
}

template <typename TInterface>
TSharedRef<TInterface, ESPMode::ThreadSafe> FGameServiceLocator::ResolveRequired(FName ServiceName) const {
    TSharedPtr<TInterface, ESPMode::ThreadSafe> Resolved = Resolve<TInterface>(ServiceName);
    const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
    checkf(
        Resolved.IsValid(),
        TEXT("FGameServiceLocator 无法解析必需服务 [%s]（类型指纹=%llu）"),
        *ServiceName.ToString(),
        ServiceId
    );
    return Resolved.ToSharedRef();
}

template <typename TInterface>
bool FGameServiceLocator::HasService(FName ServiceName) const {
    const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
    FReadScopeLock ReadLock(Lock);
    if (ServiceName.IsNone()) {
        return TypeServices.Contains(ServiceId);
    }
    const FNamedServiceEntry* Found = NamedServices.Find(ServiceName);
    return Found != nullptr && Found->TypeId == ServiceId;
}

template <typename TInterface>
bool FGameServiceLocator::UnregisterService() {
    const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
    TSharedPtr<void, ESPMode::ThreadSafe> RetiredInstance;
    bool bRemoved = false;
    {
        FWriteScopeLock WriteLock(Lock);
        bRemoved = TypeServices.RemoveAndCopyValue(ServiceId, RetiredInstance);
    }
    if (bRemoved) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】注销类型服务：指纹=%llu。"), ServiceId);
    }
    return bRemoved;
}

template <typename TInterface>
bool FGameServiceLocator::UnregisterServiceIfMatches(const TWeakPtr<void, ESPMode::ThreadSafe>& ExpectedInstance) {
    const TSharedPtr<void, ESPMode::ThreadSafe> Expected = ExpectedInstance.Pin();
    if (!Expected.IsValid()) {
        return false;
    }
    const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
    TSharedPtr<void, ESPMode::ThreadSafe> RetiredInstance;
    bool bRemoved = false;
    {
        FWriteScopeLock WriteLock(Lock);
        const FSetElementId FoundId = TypeServices.FindId(ServiceId);
        if (FoundId.IsValidId() && TypeServices.Get(FoundId).Value.Get() == Expected.Get()) {
            RetiredInstance = MoveTemp(TypeServices.Get(FoundId).Value);
            TypeServices.Remove(FoundId);
            bRemoved = true;
        }
    }
    if (bRemoved) {
        GAMECORE_LOG(LogGameCoreService, Verbose, TEXT("【服务定位器】按实例匹配注销类型服务：指纹=%llu。"), ServiceId);
    }
    return bRemoved;
}
