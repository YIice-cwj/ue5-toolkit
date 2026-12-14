/**
 * @file TCachedConfigHandle.h
 * @brief 零哈希高性能响应式配置句柄（热重载自同步 · 零哈希开销 · 线程安全）
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"

#include <atomic>
#include <type_traits>

#include "Config/FConfigRegistry.h"

/**
 * @brief 响应式缓存配置句柄
 * @tparam T 配置值类型（必须为 Game::Config::FConfigVariant 支持的类型之一）
 */
template<typename T>
class TCachedConfigHandle {
    static_assert(
        Game::Config::bIsSupportedConfigValue<T>,
        "TCachedConfigHandle<T> 仅支持 Game::Config::FConfigVariant 兼容的配置类型。"
    );

public:
    /**
     * @brief 局部值代理对象（支持 -> 成员直连访问，完全杜绝多线程锁逃逸与悬垂指针）
     */
    struct FArrowProxy {
        T Value;

        /**
         * @brief 代理内部值指针获取
         * @return 常量指针
         */
        [[nodiscard]] const T* operator->() const noexcept {
            return &Value;
        }
    };

private:
    /**
     * @brief 句柄内部共享状态（携带单调 BindGeneration 防止跨世界 Rebind 过期回调覆盖）
     */
    struct FState {
        using FValueStorage = std::conditional_t<std::is_arithmetic_v<T>, std::atomic<T>, T>;

        /**
         * @brief 在持有 DataLock 写锁的前提下同步更新缓存值存储
         * @param InValue 新配置值
         */
        void StoreCachedValueLocked(const T& InValue) {
            if constexpr (std::is_arithmetic_v<T>) {
                CachedValue.store(InValue, std::memory_order_release);
            } else {
                CachedValue = InValue;
            }
        }

        FName KeyName;
        T FallbackValue{};
        mutable FRWLock DataLock;
        FValueStorage CachedValue{};
        uint64 BindGeneration = 0;
        bool bIsBound = false;
        TSharedPtr<FObserverSubscription> Subscription;
        TFunction<void(const T&)> OnChangedCallback;
    };

public:
    /**
     * @brief 默认构造函数（预分配共享内部状态以消除并发读写指针竞争）
     */
    TCachedConfigHandle()
        : State(MakeShared<FState>()) {
    }

    /**
     * @brief 构造并立即绑定到目标配置注册表（传入 NAME_None 时保留回退值但处于未绑定态）
     * @param InKeyName 配置键名
     * @param InFallbackValue 配置未就绪或键名为 NAME_None 时的回退值
     * @param WorldContextObject 关联的世界上下文对象（为空表示全局根注册表）
     */
    explicit TCachedConfigHandle(FName InKeyName, T InFallbackValue = T{}, const UObject* WorldContextObject = nullptr)
        : State(MakeShared<FState>()) {
        if (InKeyName.IsNone()) {
            State->FallbackValue = MoveTemp(InFallbackValue);
            State->StoreCachedValueLocked(State->FallbackValue);
            return;
        }
        BindToRegistry(InKeyName, MoveTemp(InFallbackValue), WorldContextObject, true);
    }

    /**
     * @brief 拷贝构造函数（浅拷贝共享同一内部状态，副本与原句柄同步接收热更新）
     * @param Other 源配置句柄
     */
    TCachedConfigHandle(const TCachedConfigHandle& Other) = default;

    /**
     * @brief 拷贝赋值运算符（浅拷贝共享同一内部状态）
     * @param Other 源配置句柄
     * @return 自身引用
     */
    TCachedConfigHandle& operator=(const TCachedConfigHandle& Other) = default;
    TCachedConfigHandle(TCachedConfigHandle&& Other) noexcept = default;
    TCachedConfigHandle& operator=(TCachedConfigHandle&& Other) noexcept = default;
    ~TCachedConfigHandle() = default;

    /**
     * @brief 重新绑定到目标世界上下文的配置注册表
     * @param WorldContextObject 新的世界上下文对象
     */
    void Rebind(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 重新设置配置键并绑定（若当前句柄处于 moved-from 空状态将自动重建内部状态）
     * @param InKeyName 新配置键名（为 NAME_None 时退化为 Reset()）
     * @param InFallbackValue 新回退值
     * @param WorldContextObject 关联的世界上下文对象
     */
    void Reset(FName InKeyName, T InFallbackValue = T{}, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 重置并清空当前句柄绑定与缓存字段（保留已通过 SetOnChanged 注册的用户通知回调）
     */
    void Reset();

    /**
     * @brief 注册配置热更监听回调（旧回调在出锁后销毁以防止自死锁，重绑定期间保留已有回调）
     * @param InCallback 值变更时的通知闭包
     */
    void SetOnChanged(TFunction<void(const T&)> InCallback);

    /**
     * @brief 获取当前缓存的配置值（标量类型走零锁原子读，复合类型经读锁按值返回，无哈希表查找开销）
     * @return 当前有效配置值或回退值
     */
    [[nodiscard]] T Get() const;

    /**
     * @brief 解引用运算符
     * @return 当前有效配置值
     */
    [[nodiscard]] T operator*() const {
        return Get();
    }

    /**
     * @brief 箭头运算符（支持对结构体配置成员的安全直连访问）
     * @return 局部只读代理对象
     */
    [[nodiscard]] FArrowProxy operator->() const {
        return FArrowProxy{Get()};
    }

    /**
     * @brief 与同类型配置值的值相等性比较
     * @param Other 比较目标值
     * @return 值相等返回 true
     */
    [[nodiscard]] bool operator==(const T& Other) const {
        return Get() == Other;
    }

    /**
     * @brief 获取配置键名
     * @return 配置键名
     */
    [[nodiscard]] FName GetKey() const;

    /**
     * @brief 获取配置未命中时的回退值
     * @return 回退值
     */
    [[nodiscard]] T GetFallback() const;

    /**
     * @brief 查询句柄是否已成功从注册表获取到有效配置（而非处于回退态）
     * @return 存在已注册配置返回 true
     */
    [[nodiscard]] bool IsBound() const;

    /**
     * @brief 查询当前句柄是否已初始化有效键名
     * @return 键名非空返回 true
     */
    [[nodiscard]] bool IsValid() const {
        return State.IsValid() && !GetKey().IsNone();
    }

private:
    /**
     * @brief 统一绑定配置键与底层单锁订阅快照（单次代次推进 + 原子快照与订阅 + 过期代次自动清理）
     * @param TargetKeyName 目标配置键名（调用前保证非 NAME_None）
     * @param InFallbackValue 新回退值（仅 bApplyFallback 为 true 时覆盖）
     * @param WorldContextObject 世界上下文
     * @param bApplyFallback 是否更新回退值字段
     */
    void BindToRegistry(FName TargetKeyName, T&& InFallbackValue, const UObject* WorldContextObject, bool bApplyFallback);

private:
    TSharedPtr<FState> State;
};

template<typename T>
void TCachedConfigHandle<T>::Rebind(const UObject* WorldContextObject) {
    const FName CurrentKey = GetKey();
    if (CurrentKey.IsNone()) {
        return;
    }
    BindToRegistry(CurrentKey, T{}, WorldContextObject, false);
}

template<typename T>
void TCachedConfigHandle<T>::Reset(FName InKeyName, T InFallbackValue, const UObject* WorldContextObject) {
    if (InKeyName.IsNone()) {
        Reset();
        return;
    }
    BindToRegistry(InKeyName, MoveTemp(InFallbackValue), WorldContextObject, true);
}

template<typename T>
void TCachedConfigHandle<T>::Reset() {
    if (!State.IsValid()) {
        State = MakeShared<FState>();
        return;
    }
    TSharedPtr<FObserverSubscription> OldSubscription;
    {
        FWriteScopeLock WriteLock(State->DataLock);
        OldSubscription = MoveTemp(State->Subscription);
        State->KeyName = NAME_None;
        State->FallbackValue = T{};
        State->StoreCachedValueLocked(T{});
        State->bIsBound = false;
        ++State->BindGeneration;
    }
    if (OldSubscription.IsValid()) {
        OldSubscription->Reset();
    }
}

template<typename T>
void TCachedConfigHandle<T>::SetOnChanged(TFunction<void(const T&)> InCallback) {
    if (!State.IsValid()) {
        State = MakeShared<FState>();
    }
    TFunction<void(const T&)> OldCallback;
    {
        FWriteScopeLock WriteLock(State->DataLock);
        OldCallback = MoveTemp(State->OnChangedCallback);
        State->OnChangedCallback = MoveTemp(InCallback);
    }
}

template<typename T>
T TCachedConfigHandle<T>::Get() const {
    if (!State.IsValid()) {
        return T{};
    }
    if constexpr (std::is_arithmetic_v<T>) {
        return State->CachedValue.load(std::memory_order_acquire);
    } else {
        FReadScopeLock ReadLock(State->DataLock);
        return State->CachedValue;
    }
}

template<typename T>
FName TCachedConfigHandle<T>::GetKey() const {
    if (!State.IsValid()) {
        return NAME_None;
    }
    FReadScopeLock ReadLock(State->DataLock);
    return State->KeyName;
}

template<typename T>
T TCachedConfigHandle<T>::GetFallback() const {
    if (!State.IsValid()) {
        return T{};
    }
    FReadScopeLock ReadLock(State->DataLock);
    return State->FallbackValue;
}

template<typename T>
bool TCachedConfigHandle<T>::IsBound() const {
    if (!State.IsValid()) {
        return false;
    }
    FReadScopeLock ReadLock(State->DataLock);
    return State->bIsBound;
}

template<typename T>
void TCachedConfigHandle<T>::BindToRegistry(
    FName TargetKeyName,
    T&& InFallbackValue,
    const UObject* WorldContextObject,
    bool bApplyFallback
) {
    if (!State.IsValid()) {
        State = MakeShared<FState>();
    }

    TWeakPtr<FState> WeakState = State;
    TSharedPtr<FObserverSubscription> OldSubscription;
    uint64 ExpectedGen = 0;
    {
        FWriteScopeLock WriteLock(State->DataLock);
        OldSubscription = MoveTemp(State->Subscription);
        State->KeyName = TargetKeyName;
        if (bApplyFallback) {
            State->FallbackValue = MoveTemp(InFallbackValue);
            State->StoreCachedValueLocked(State->FallbackValue);
        }
        State->bIsBound = false;
        ExpectedGen = ++State->BindGeneration;
    }
    if (OldSubscription.IsValid()) {
        OldSubscription->Reset();
    }

    const TSharedRef<FConfigRegistry> RegistryRef = FConfigRegistry::GetShared(WorldContextObject);
    typename FConfigRegistry::template FWatchSnapshotResult<T> WatchOutcome = RegistryRef->template WatchAndSnapshot<T>(
        TargetKeyName,
        [WeakState, ExpectedGen](const T& NewValue) {
            const TSharedPtr<FState> Pinned = WeakState.Pin();
            if (!Pinned.IsValid()) {
                return;
            }
            TFunction<void(const T&)> UserCallbackToInvoke;
            {
                FWriteScopeLock WriteLock(Pinned->DataLock);
                if (Pinned->BindGeneration != ExpectedGen) {
                    return;
                }
                Pinned->StoreCachedValueLocked(NewValue);
                Pinned->bIsBound = true;
                UserCallbackToInvoke = Pinned->OnChangedCallback;
            }
            if (UserCallbackToInvoke) {
                UserCallbackToInvoke(NewValue);
            }
        }
    );

    TSharedPtr<FObserverSubscription> SupersededSubscription;
    {
        FWriteScopeLock WriteLock(State->DataLock);
        if (State->BindGeneration != ExpectedGen) {
            SupersededSubscription = MoveTemp(WatchOutcome.Subscription);
        } else {
            SupersededSubscription = MoveTemp(State->Subscription);
            State->Subscription = MoveTemp(WatchOutcome.Subscription);
            if (!State->bIsBound) {
                State->bIsBound = WatchOutcome.InitialValue.IsSet();
                State->StoreCachedValueLocked(WatchOutcome.InitialValue.IsSet() ? *WatchOutcome.InitialValue : State->FallbackValue);
            }
        }
    }
    if (SupersededSubscription.IsValid()) {
        SupersededSubscription->Reset();
    }
}
