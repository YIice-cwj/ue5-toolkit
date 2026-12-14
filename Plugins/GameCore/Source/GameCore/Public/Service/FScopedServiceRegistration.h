/**
 * @file FScopedServiceRegistration.h
 * @brief RAII 服务注册守卫模板（作用域或子系统退出时自动安全注销服务，防世界销毁悬垂）
 */

#pragma once

#include "CoreMinimal.h"
#include "Service/FGameServiceLocator.h"

/**
 * @brief RAII 服务注册守卫（构造时注册服务，析构时自动从原定位器注销；支持移动，禁止拷贝）
 * @tparam TInterface 注册的服务抽象接口类型
 */
template <typename TInterface>
class [[nodiscard]] FScopedServiceRegistration {
public:
    FScopedServiceRegistration() = default;

    /**
     * @brief 向指定服务定位器注册服务并接管其注销生命周期
     * @param InLocator 目标服务定位器共享引用
     * @param ServiceInstance 服务实现共享引用
     * @param InServiceName 可选具名服务标识（NAME_None 表示按接口类型注册）
     */
    explicit FScopedServiceRegistration(
        const TSharedRef<FGameServiceLocator>& InLocator,
        TSharedRef<TInterface, ESPMode::ThreadSafe> ServiceInstance,
        FName InServiceName = NAME_None
    )
        : WeakLocator(InLocator)
        , RegisteredInstance(StaticCastSharedPtr<void>(TSharedPtr<TInterface, ESPMode::ThreadSafe>(ServiceInstance)))
        , ServiceName(InServiceName)
        , bActive(true) {
        InLocator->template RegisterService<TInterface>(MoveTemp(ServiceInstance), InServiceName);
    }

    /**
     * @brief 向指定世界上下文或全局服务定位器注册服务并接管其注销生命周期
     * @param ServiceInstance 服务实现共享引用
     * @param InServiceName 可选具名服务标识
     * @param WorldContextObject 世界上下文对象（为空表示全局定位器）
     */
    explicit FScopedServiceRegistration(
        TSharedRef<TInterface, ESPMode::ThreadSafe> ServiceInstance,
        FName InServiceName = NAME_None,
        const UObject* WorldContextObject = nullptr
    )
        : RegisteredInstance(StaticCastSharedPtr<void>(TSharedPtr<TInterface, ESPMode::ThreadSafe>(ServiceInstance)))
        , ServiceName(InServiceName)
        , bActive(true) {
        const TSharedRef<FGameServiceLocator> Locator = FGameServiceLocator::GetShared(WorldContextObject);
        WeakLocator = Locator;
        Locator->template RegisterService<TInterface>(MoveTemp(ServiceInstance), InServiceName);
    }

    /**
     * @brief 析构函数：自动注销已注册的服务（若定位器已随世界销毁或已被其他新实例覆盖则安全跳过）
     */
    ~FScopedServiceRegistration() {
        Reset();
    }

    FScopedServiceRegistration(const FScopedServiceRegistration&) = delete;
    FScopedServiceRegistration& operator=(const FScopedServiceRegistration&) = delete;

    /**
     * @brief 移动构造函数（转移注销权并置源守卫失效）
     * @param Other 源注册守卫
     */
    FScopedServiceRegistration(FScopedServiceRegistration&& Other) noexcept
        : WeakLocator(MoveTemp(Other.WeakLocator))
        , RegisteredInstance(MoveTemp(Other.RegisteredInstance))
        , ServiceName(Other.ServiceName)
        , bActive(Other.bActive) {
        Other.bActive = false;
        Other.ServiceName = NAME_None;
    }

    /**
     * @brief 移动赋值运算符（先注销自身旧服务，再接管源守卫状态）
     * @param Other 源注册守卫
     * @return 自身引用
     */
    FScopedServiceRegistration& operator=(FScopedServiceRegistration&& Other) noexcept {
        if (this != &Other) {
            Reset();
            WeakLocator = MoveTemp(Other.WeakLocator);
            RegisteredInstance = MoveTemp(Other.RegisteredInstance);
            ServiceName = Other.ServiceName;
            bActive = Other.bActive;
            Other.bActive = false;
            Other.ServiceName = NAME_None;
        }
        return *this;
    }

    /**
     * @brief 主动注销服务并置守卫失效（仅当定位器中当前槽位仍为本守卫所注册实例时执行移除，幂等安全）
     */
    void Reset() {
        if (!bActive) {
            return;
        }
        bActive = false;
        const FName TargetName = ServiceName;
        const TWeakPtr<void, ESPMode::ThreadSafe> TargetInstance = MoveTemp(RegisteredInstance);
        ServiceName = NAME_None;
        if (const TSharedPtr<FGameServiceLocator> Pinned = WeakLocator.Pin()) {
            if (TargetName.IsNone()) {
                Pinned->template UnregisterServiceIfMatches<TInterface>(TargetInstance);
            } else {
                Pinned->UnregisterServiceIfMatches(
                    TargetName,
                    Game::Core::GetTypeFingerprint<TInterface>(),
                    TargetInstance
                );
            }
        }
        WeakLocator.Reset();
    }

    /**
     * @brief 查询注册守卫当前是否处于活跃状态（包含对应注册实例仍未被覆写/注销的校验）
     * @return 仍处于活跃状态且关联定位器与注册实例均有效返回 true
     */
    [[nodiscard]] bool IsActive() const noexcept {
        return bActive && WeakLocator.IsValid() && RegisteredInstance.IsValid();
    }

    /**
     * @brief 布尔显式类型转换运算符
     * @return 守卫处于活跃状态且关联定位器存活返回 true
     */
    [[nodiscard]] explicit operator bool() const noexcept {
        return IsActive();
    }

private:
    TWeakPtr<FGameServiceLocator> WeakLocator;
    TWeakPtr<void, ESPMode::ThreadSafe> RegisteredInstance;
    FName ServiceName;
    bool bActive = false;
};
