/**
 * @file FValueObserver.h
 * @brief 通用值观察者（继承统一监听基类）：值语义 + 类型化多播 + RAII 订阅守卫
 */

#pragma once

#include "CoreMinimal.h"
#include "Listener/FObserverBase.h"
#include "Listener/FObserverState.h"
#include "Listener/FObserverSubscription.h"
#include "Logging/GameCoreLog.h"

class UObject;

/**
 * @brief 通用值观察者模板（声明与接口契约）
 * @tparam T 被观察的值类型
 */
template<typename T>
class FValueObserver : public FObserverBase {
public:
    using ValueType = T;
    using ConstReference = const T&;
    using FListener = TFunction<void(ConstReference)>;

    /**
     * @brief 构造通用值观察者实例
     * @param ObserverName 观察者唯一名称（用于生成对应的开关配置键 Listener.{Name}.Enabled）
     * @param InitialValue 可选初始值（默认值初始化）
     */
    explicit FValueObserver(const FName& ObserverName, ConstReference InitialValue = ValueType{});

    /**
     * @brief 线程安全提交新值，监听器快照随通知入队并在出锁后按实例 FIFO 派发
     * @param InValue 待赋予的新值常量引用
     */
    void Set(ConstReference InValue);

    /**
     * @brief 仅在值确实发生变化时提交新值并广播（需要 T 支持相等比较）
     * @param InValue 待赋予的新值常量引用
     * @return 值发生变更并完成提交返回 true，未变化返回 false
     */
    bool SetIfChanged(ConstReference InValue);

    /**
     * @brief 获取当前值副本并通过修改闭包变换后提交新值（非原子读-改-写：遵循锁外执行用户闭包原则）
     * @param Mutator 原地修改值副本的闭包
     */
    void Update(TFunctionRef<void(ValueType&)> Mutator);

    /**
     * @brief 线程安全获取当前值的副本（锁内拷贝后出锁，调用方持有独立副本）
     * @return 当前值的深拷贝
     */
    [[nodiscard]] ValueType Get() const;

    /**
     * @brief 注册监听回调
     * @param InListener 接收到新值时的回调闭包
     * @return RAII 订阅守卫共享引用；业务方必须持有，析构即自动注销
     */
    [[nodiscard]] TSharedRef<FObserverSubscription> Subscribe(FListener InListener);

    /**
     * @brief 注册监听回调并绑定 Owner 生命周期（Owner 销毁后回调自动跳过；传入非空 Owner 时必须在 GameThread 调用）
     * @param Owner 归属的 UObject 对象指针
     * @param InListener 接收到新值时的回调闭包
     * @return RAII 订阅守卫共享引用
     */
    [[nodiscard]] TSharedRef<FObserverSubscription> Subscribe(UObject* Owner, FListener InListener);

    /**
     * @brief 注册监听回调并回放当前值
     * @param InListener 接收到新值时的回调闭包
     * @return RAII 订阅守卫共享引用
     */
    [[nodiscard]] TSharedRef<FObserverSubscription> SubscribeWithReplay(FListener InListener);

    /**
     * @brief 注册监听回调并回放当前值（绑定 Owner 生命周期；传入非空 Owner 时必须在 GameThread 调用）
     * @param Owner 归属的 UObject 对象指针
     * @param InListener 接收到新值时的回调闭包
     * @return RAII 订阅守卫共享引用
     */
    [[nodiscard]] TSharedRef<FObserverSubscription> SubscribeWithReplay(UObject* Owner, FListener InListener);

    /**
     * @brief 查询当前已注册的活跃监听条目总数
     * @return 监听者数量
     */
    [[nodiscard]] int32 NumListeners() const;

    /**
     * @brief 检查当前是否存在活跃监听条目
     * @return 存在活跃监听者返回 true
     */
    [[nodiscard]] bool HasListeners() const {
        return NumListeners() > 0;
    }

private:
    TSharedRef<FObserverState<ValueType>> State;
};

template<typename T>
FValueObserver<T>::FValueObserver(const FName& ObserverName, ConstReference InitialValue)
    : FObserverBase(ObserverName)
    , State(MakeShared<FObserverState<ValueType>>(InitialValue)) {
}

template<typename T>
void FValueObserver<T>::Set(ConstReference InValue) {
    const bool bBroadcast = IsBroadcastEnabled();
    const bool bShouldDrain = State->SetValueAndPurge(InValue, bBroadcast);
    if (bBroadcast) {
        IncrementVersion();
    }
    if (bShouldDrain) {
        State->DrainNotifications();
    }
}

template<typename T>
bool FValueObserver<T>::SetIfChanged(ConstReference InValue) {
    if (Get() == InValue) {
        return false;
    }
    Set(InValue);
    return true;
}

template<typename T>
void FValueObserver<T>::Update(TFunctionRef<void(ValueType&)> Mutator) {
    ValueType UpdatedValue = Get();
    Mutator(UpdatedValue);
    Set(UpdatedValue);
}

template<typename T>
typename FValueObserver<T>::ValueType FValueObserver<T>::Get() const {
    return State->GetValue();
}

template<typename T>
TSharedRef<FObserverSubscription> FValueObserver<T>::Subscribe(FListener InListener) {
    return Subscribe(nullptr, MoveTemp(InListener));
}

template<typename T>
TSharedRef<FObserverSubscription> FValueObserver<T>::Subscribe(UObject* Owner, FListener InListener) {
    ensureMsgf(
        Owner == nullptr || IsInGameThread(),
        TEXT("FValueObserver::Subscribe 绑定非空 UObject 宿主时必须在游戏主线程调用。")
    );
    const TSharedRef<FObserverSubscription> Subscription = MakeShared<FObserverSubscription>();
    if (!InListener) {
        GAMECORE_LOG(LogGameCoreListener, Verbose, TEXT("【值观察者】观察者 [%s] 忽略空回调订阅请求。"), *GetObserverName().ToString());
        return Subscription;
    }
    Subscription->Initialize(State, State->AddListener(MoveTemp(InListener), TWeakObjectPtr<UObject>(Owner)));
    return Subscription;
}

template<typename T>
TSharedRef<FObserverSubscription> FValueObserver<T>::SubscribeWithReplay(FListener InListener) {
    return SubscribeWithReplay(nullptr, MoveTemp(InListener));
}

template<typename T>
TSharedRef<FObserverSubscription> FValueObserver<T>::SubscribeWithReplay(UObject* Owner, FListener InListener) {
    ensureMsgf(
        Owner == nullptr || IsInGameThread(),
        TEXT("FValueObserver::SubscribeWithReplay 绑定非空 UObject 宿主时必须在游戏主线程调用。")
    );
    const TSharedRef<FObserverSubscription> Subscription = MakeShared<FObserverSubscription>();
    if (!InListener) {
        GAMECORE_LOG(LogGameCoreListener, Verbose, TEXT("【值观察者】观察者 [%s] 忽略空回调回放订阅请求。"), *GetObserverName().ToString());
        return Subscription;
    }
    const typename FObserverState<ValueType>::FSubscribeSnapshot Snapshot =
        State->AddListenerWithReplay(MoveTemp(InListener), TWeakObjectPtr<UObject>(Owner));
    Subscription->Initialize(State, Snapshot.SubscriptionId);
    if (Snapshot.bShouldDrain) {
        State->DrainNotifications();
    }
    return Subscription;
}

template<typename T>
int32 FValueObserver<T>::NumListeners() const {
    return State->NumListeners();
}
