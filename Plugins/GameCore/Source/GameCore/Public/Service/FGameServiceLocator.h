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

/**
 * @brief 纯 C++ 线程安全服务定位器（支持全局根定位器与基于 WorldContextObject 的 PIE 隔离实例）
 */
class GAMECORE_API FGameServiceLocator {
public:
    FGameServiceLocator() = default;
    ~FGameServiceLocator();

    FGameServiceLocator(const FGameServiceLocator&) = delete;
    FGameServiceLocator& operator=(const FGameServiceLocator&) = delete;
    FGameServiceLocator(FGameServiceLocator&&) = delete;
    FGameServiceLocator& operator=(FGameServiceLocator&&) = delete;

    /**
     * @brief 获取服务定位器共享指针（支持 World 上下文隔离；推荐跨帧持有使用）
     * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根定位器）
     * @return 服务定位器强引用共享指针
     */
    [[nodiscard]] static TSharedPtr<FGameServiceLocator> GetShared(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 获取全局或世界隔离的服务定位器引用
     * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根定位器）
     * @return 服务定位器引用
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
    ) {
        const TSharedPtr<TInterface, ESPMode::ThreadSafe> InterfacePtr = ServiceInstance;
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
                LogGameCore,
                Warning,
                TEXT("【服务定位器】覆盖已注册服务：服务名=[%s]，类型指纹=%llu。"),
                *ServiceName.ToString(),
                ServiceId
            );
        } else {
            GAMECORE_LOG(
                LogGameCore,
                Verbose,
                TEXT("【服务定位器】注册服务：服务名=[%s]，类型指纹=%llu。"),
                *ServiceName.ToString(),
                ServiceId
            );
        }
    }

    /**
     * @brief 获取已注册的类型单例或具名服务（具名服务严格校验类型指纹）
     * @tparam TInterface 抽象接口类型
     * @param ServiceName 可选具名服务标识（为 NAME_None 时按类型解析）
     * @return 存在且类型匹配返回共享指针，未注册或类型不匹配返回 nullptr
     */
    template <typename TInterface>
    [[nodiscard]] TSharedPtr<TInterface, ESPMode::ThreadSafe> Resolve(FName ServiceName = NAME_None) const {
        const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
        FReadScopeLock ReadLock(Lock);

        if (ServiceName.IsNone()) {
            if (const TSharedPtr<void, ESPMode::ThreadSafe>* Found = TypeServices.Find(ServiceId)) {
                return StaticCastSharedPtr<TInterface>(*Found);
            }
            GAMECORE_LOG(LogGameCore, Verbose, TEXT("【服务定位器】未找到类型服务：指纹=%llu。"), ServiceId);
            return nullptr;
        }

        const FNamedServiceEntry* Found = NamedServices.Find(ServiceName);
        if (Found == nullptr) {
            GAMECORE_LOG(LogGameCore, Verbose, TEXT("【服务定位器】未找到具名服务：服务名=[%s]。"), *ServiceName.ToString());
            return nullptr;
        }
        if (Found->TypeId != ServiceId) {
            GAMECORE_LOG(
                LogGameCore,
                Warning,
                TEXT("【服务定位器】具名服务 [%s] 类型指纹不匹配：期望指纹=%llu，实际指纹=%llu。"),
                *ServiceName.ToString(),
                ServiceId,
                Found->TypeId
            );
            return nullptr;
        }
        return StaticCastSharedPtr<TInterface>(Found->Instance);
    }

    /**
     * @brief 获取已注册的强引用服务（未注册或类型不匹配时触发断言，适用于系统关键依赖）
     * @tparam TInterface 抽象接口类型
     * @param ServiceName 可选具名服务标识
     * @return 线程安全共享引用
     */
    template <typename TInterface>
    [[nodiscard]] TSharedRef<TInterface, ESPMode::ThreadSafe> ResolveRequired(FName ServiceName = NAME_None) const {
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

    /**
     * @brief 查询类型单例服务是否已注册
     * @tparam TInterface 抽象接口类型
     * @return 已注册返回 true
     */
    template <typename TInterface>
    [[nodiscard]] bool HasService() const {
        const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
        FReadScopeLock ReadLock(Lock);
        return TypeServices.Contains(ServiceId);
    }

    /**
     * @brief 查询指定名称且匹配接口类型指纹的具名服务是否已注册
     * @tparam TInterface 抽象接口类型
     * @param ServiceName 具名服务标识
     * @return 存在且类型匹配返回 true
     */
    template <typename TInterface>
    [[nodiscard]] bool HasService(FName ServiceName) const {
        if (ServiceName.IsNone()) {
            return false;
        }
        const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
        FReadScopeLock ReadLock(Lock);
        const FNamedServiceEntry* Found = NamedServices.Find(ServiceName);
        return Found != nullptr && Found->TypeId == ServiceId;
    }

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
    bool UnregisterService() {
        const uint64 ServiceId = Game::Core::GetTypeFingerprint<TInterface>();
        TSharedPtr<void, ESPMode::ThreadSafe> RetiredInstance;
        bool bRemoved = false;
        {
            FWriteScopeLock WriteLock(Lock);
            bRemoved = TypeServices.RemoveAndCopyValue(ServiceId, RetiredInstance);
        }
        if (bRemoved) {
            GAMECORE_LOG(LogGameCore, Verbose, TEXT("【服务定位器】注销类型服务：指纹=%llu。"), ServiceId);
        }
        return bRemoved;
    }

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
    struct FNamedServiceEntry {
        uint64 TypeId = 0ULL;
        TSharedPtr<void, ESPMode::ThreadSafe> Instance;
    };

    mutable FRWLock Lock;
    TMap<uint64, TSharedPtr<void, ESPMode::ThreadSafe>> TypeServices;
    TMap<FName, FNamedServiceEntry> NamedServices;
};
