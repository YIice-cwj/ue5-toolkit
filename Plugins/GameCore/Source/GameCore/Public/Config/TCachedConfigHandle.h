/**
 * @file TCachedConfigHandle.h
 * @brief 零哈希高性能响应式配置句柄（热重载自同步 · 零哈希开销 · 线程安全）
 */

#pragma once

#include "CoreMinimal.h"

#include <atomic>
#include <type_traits>

#include "Config/FConfigRegistry.h"
#include "Misc/ScopeRWLock.h"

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
        const T* operator->() const noexcept {
            return &Value;
        }
    };

    /**
     * @brief 默认构造函数（预分配共享内部状态以消除并发读写指针竞争）
     */
    TCachedConfigHandle()
        : State(MakeShared<FState>()) {
    }

    /**
     * @brief 构造并立即绑定到目标配置注册表
     * @param InKeyName 配置键名
     * @param InFallbackValue 配置未就绪时的回退值
     * @param WorldContextObject 关联的世界上下文对象（为空表示全局根注册表）
     */
    explicit TCachedConfigHandle(FName InKeyName, T InFallbackValue = T{}, const UObject* WorldContextObject = nullptr)
        : State(MakeShared<FState>()) {
        InitAndBind(InKeyName, MoveTemp(InFallbackValue), WorldContextObject);
    }

    TCachedConfigHandle(const TCachedConfigHandle& Other) = default;
    TCachedConfigHandle& operator=(const TCachedConfigHandle& Other) = default;
    TCachedConfigHandle(TCachedConfigHandle&& Other) noexcept = default;
    TCachedConfigHandle& operator=(TCachedConfigHandle&& Other) noexcept = default;
    ~TCachedConfigHandle() = default;

    /**
     * @brief 重新绑定到目标世界上下文的配置注册表
     * @param WorldContextObject 新的世界上下文对象
     */
    void Rebind(const UObject* WorldContextObject = nullptr) {
        const FName CurrentKey = GetKey();
        if (CurrentKey.IsNone()) {
            return;
        }
        BindInternal(CurrentKey, WorldContextObject);
    }

    /**
     * @brief 重新设置配置键并绑定
     * @param InKeyName 新配置键名
     * @param InFallbackValue 新回退值
     * @param WorldContextObject 关联的世界上下文对象
     */
    void Reset(FName InKeyName, T InFallbackValue = T{}, const UObject* WorldContextObject = nullptr) {
        InitAndBind(InKeyName, MoveTemp(InFallbackValue), WorldContextObject);
    }

    /**
     * @brief 重置并清空当前句柄所有绑定与缓存（原地加锁重置，避免并发读取时指针竞争）
     */
    void Reset() {
        if (!State.IsValid()) {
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

    /**
     * @brief 获取当前缓存的配置值（标量类型走零锁原子读，复合类型经读锁按值返回，无哈希表查找开销）
     * @return 当前有效配置值或回退值
     */
    [[nodiscard]] T Get() const {
        if (!State.IsValid()) {
            return T{};
        }
        if constexpr (std::is_arithmetic_v<T>) {
            return State->AtomicCachedValue.load(std::memory_order_acquire);
        } else {
            FReadScopeLock ReadLock(State->DataLock);
            return State->CachedValue;
        }
    }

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
    [[nodiscard]] FName GetKey() const {
        if (!State.IsValid()) {
            return NAME_None;
        }
        FReadScopeLock ReadLock(State->DataLock);
        return State->KeyName;
    }

    /**
     * @brief 获取配置未命中时的回退值
     * @return 回退值
     */
    [[nodiscard]] T GetFallback() const {
        if (!State.IsValid()) {
            return T{};
        }
        FReadScopeLock ReadLock(State->DataLock);
        return State->FallbackValue;
    }

    /**
     * @brief 查询句柄是否已成功从注册表获取到有效配置（而非处于回退态）
     * @return 存在已注册配置返回 true
     */
    [[nodiscard]] bool IsBound() const {
        if (!State.IsValid()) {
            return false;
        }
        FReadScopeLock ReadLock(State->DataLock);
        return State->bIsBound;
    }

    /**
     * @brief 查询当前句柄是否已初始化有效键名
     * @return 键名非空返回 true
     */
    [[nodiscard]] bool IsValid() const {
        return !GetKey().IsNone();
    }

    /**
     * @brief 注册配置热更监听回调（支持在默认构造后先设置回调再调用 Reset 绑定键名，且重绑定时保留已有回调）
     * @param InCallback 值变更时的通知闭包
     */
    void SetOnChanged(TFunction<void(const T&)> InCallback) {
        if (!State.IsValid()) {
            return;
        }
        FWriteScopeLock WriteLock(State->DataLock);
        State->OnChangedCallback = MoveTemp(InCallback);
    }

private:
    struct FEmptyAtomicStorage {};

    /**
     * @brief 句柄内部共享状态（携带单调 BindGeneration 防止跨世界 Rebind 过期回调覆盖）
     */
    struct FState {
        using FAtomicMirror = std::conditional_t<std::is_arithmetic_v<T>, std::atomic<T>, FEmptyAtomicStorage>;

        FName KeyName;
        T FallbackValue{};
        mutable FRWLock DataLock;
        T CachedValue{};
        FAtomicMirror AtomicCachedValue{};
        uint64 BindGeneration = 0;
        bool bIsBound = false;
        TSharedPtr<FObserverSubscription> Subscription;
        TFunction<void(const T&)> OnChangedCallback;

        /**
         * @brief 在持有 DataLock 写锁的前提下同步更新缓存值与标量原子镜像
         * @param InValue 新配置值
         */
        void StoreCachedValueLocked(const T& InValue) {
            CachedValue = InValue;
            if constexpr (std::is_arithmetic_v<T>) {
                AtomicCachedValue.store(InValue, std::memory_order_release);
            }
        }
    };

    /**
     * @brief 初始化或复用内部状态并执行绑定（直接预查初始值以避免重置期间短暂闪烁回退值）
     * @param InKeyName 配置键名
     * @param InFallbackValue 回退值
     * @param WorldContextObject 世界上下文
     */
    void InitAndBind(FName InKeyName, T&& InFallbackValue, const UObject* WorldContextObject) {
        if (!State.IsValid()) {
            return;
        }
        if (InKeyName.IsNone()) {
            Reset();
            return;
        }

        const TSharedPtr<FConfigRegistry> RegistryPtr = FConfigRegistry::GetShared(WorldContextObject);
        const TOptional<T> PreFetchedValue = RegistryPtr->GetConfigOptional<T>(InKeyName);

        TSharedPtr<FObserverSubscription> OldSubscription;
        {
            FWriteScopeLock WriteLock(State->DataLock);
            OldSubscription = MoveTemp(State->Subscription);
            State->KeyName = InKeyName;
            State->FallbackValue = MoveTemp(InFallbackValue);
            State->bIsBound = PreFetchedValue.IsSet();
            State->StoreCachedValueLocked(PreFetchedValue.IsSet() ? *PreFetchedValue : State->FallbackValue);
            ++State->BindGeneration;
        }
        if (OldSubscription.IsValid()) {
            OldSubscription->Reset();
        }

        BindInternal(InKeyName, WorldContextObject);
    }

    /**
     * @brief 执行底层订阅与最新值同步（携带 BindGeneration 代次校验阻断跨世界过期回调）
     * @param TargetKeyName 目标配置键名
     * @param WorldContextObject 世界上下文
     */
    void BindInternal(FName TargetKeyName, const UObject* WorldContextObject) {
        const TSharedPtr<FConfigRegistry> RegistryPtr = FConfigRegistry::GetShared(WorldContextObject);
        FConfigRegistry& Registry = *RegistryPtr;

        TWeakPtr<FState> WeakState = State;
        TSharedPtr<FObserverSubscription> OldSubscription;
        uint64 ExpectedGen = 0;
        {
            FWriteScopeLock WriteLock(State->DataLock);
            OldSubscription = MoveTemp(State->Subscription);
            State->bIsBound = false;
            ExpectedGen = ++State->BindGeneration;
        }
        if (OldSubscription.IsValid()) {
            OldSubscription->Reset();
        }

        TSharedRef<FObserverSubscription> NewSubscription = Registry.WatchConfig<T>(
            TargetKeyName,
            [WeakState, TargetKeyName, ExpectedGen](const T& NewValue) {
                const TSharedPtr<FState> Pinned = WeakState.Pin();
                if (!Pinned.IsValid()) {
                    return;
                }
                TFunction<void(const T&)> UserCallbackToInvoke;
                {
                    FWriteScopeLock WriteLock(Pinned->DataLock);
                    if (Pinned->KeyName != TargetKeyName || Pinned->BindGeneration != ExpectedGen) {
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

        const TOptional<T> InitialValue = Registry.GetConfigOptional<T>(TargetKeyName);
        TSharedPtr<FObserverSubscription> SupersededSubscription;
        {
            FWriteScopeLock WriteLock(State->DataLock);
            if (State->KeyName != TargetKeyName || State->BindGeneration != ExpectedGen) {
                SupersededSubscription = NewSubscription;
            } else {
                SupersededSubscription = MoveTemp(State->Subscription);
                State->Subscription = MoveTemp(NewSubscription);
                if (!State->bIsBound) {
                    State->bIsBound = InitialValue.IsSet();
                    State->StoreCachedValueLocked(InitialValue.IsSet() ? *InitialValue : State->FallbackValue);
                }
            }
        }
        if (SupersededSubscription.IsValid()) {
            SupersededSubscription->Reset();
        }
    }

private:
    TSharedPtr<FState> State;
};
