/**
 * @file FValueObserverTest.cpp
 * @brief 通用值观察者测试（订阅即回放 / 启停开关），Shipping 构建自动剔除
 */

#include "Listener/FValueObserver.h"
#include "Config/FConfigRegistry.h"

#if WITH_AUTOMATION_TESTS

#include "Async/Async.h"
#include "Async/FGameThreadTaskRunner.h"
#include "Async/TaskGraphInterfaces.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "Tests/EnsureScope.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameValueObserverReplayTest, "Game.Core.Listener.Observer.ReplayAndToggle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 订阅即得当前值、启停开关静默跳过广播、守卫析构注销
 * @param Parameters 框架参数
 * @return 全部断言通过返回 true
 */
bool FGameValueObserverReplayTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FValueObserver<int32> Observer(FName(TEXT("UnitTest.Observer.ReplayToggle")));
    Observer.Set(5);

    TArray<int32> Received;
    TSharedPtr<FObserverSubscription> Subscription = Observer.SubscribeWithReplay(
        [&Received](const int32& Value) {
            Received.Add(Value);
        });
    TestEqual(TEXT("订阅即回放当前值"), Received.Num(), 1);
    TestEqual(TEXT("回放值等于当前值"), Received[0], 5);
    TestEqual(TEXT("Get 返回当前值副本"), Observer.Get(), 5);

    Observer.Set(7);
    TestEqual(TEXT("更新后收到新值"), Received.Num(), 2);
    TestEqual(TEXT("更新值正确"), Received[1], 7);

    Observer.SetEnabled(false);
    Observer.Set(9);
    TestEqual(TEXT("禁用后广播被静默跳过"), Received.Num(), 2);

    FConfigRegistry::Get().SetConfig<bool>(FName(TEXT("Listener.UnitTest.Observer.ReplayToggle.Enabled")), true);
    TestTrue(TEXT("通过 FConfigRegistry 热更新可恢复启用态"), Observer.IsEnabled());
    Observer.Set(11);
    TestEqual(TEXT("重新启用后广播恢复"), Received.Num(), 3);
    if (Received.Num() >= 3) {
        TestEqual(TEXT("重新启用后的值正确"), Received[2], 11);
    }

    Subscription.Reset();
    Observer.Set(13);
    TestEqual(TEXT("守卫析构后不再收到广播"), Received.Num(), 3);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameValueObserverCommitOrderTest, "Game.Core.Listener.Observer.NotificationCommitOrder",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证并发值提交捕获各自载荷并严格按提交顺序完成通知
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameValueObserverCommitOrderTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FValueObserver<int32> Observer(FName(TEXT("UnitTest.Observer.NotificationCommitOrder")));
    FEvent* FirstEntered = FPlatformProcess::GetSynchEventFromPool(false);
    FEvent* ReleaseFirst = FPlatformProcess::GetSynchEventFromPool(false);
    FCriticalSection ReceivedMutex;
    TArray<int32> Received;
    const TSharedRef<FObserverSubscription> Subscription = Observer.Subscribe(
        [FirstEntered, ReleaseFirst, &ReceivedMutex, &Received](const int32& Value) {
            if (Value == 1) {
                FirstEntered->Trigger();
                ReleaseFirst->Wait();
            }
            FScopeLock Lock(&ReceivedMutex);
            Received.Add(Value);
        });

    TFuture<void> Writer = Async(EAsyncExecution::Thread, [&Observer]() {
        Observer.Set(1);
    });
    TestTrue(TEXT("首个通知已进入回调"), FirstEntered->Wait(5000));
    Observer.Set(2);
    ReleaseFirst->Trigger();
    Writer.Wait();

    TestEqual(TEXT("两次提交各回调一次"), Received.Num(), 2);
    if (Received.Num() == 2) {
        TestEqual(TEXT("通知一先于通知二完成"), Received[0], 1);
        TestEqual(TEXT("通知二不会被读取为重复值"), Received[1], 2);
    }

    FPlatformProcess::ReturnSynchEventToPool(FirstEntered);
    FPlatformProcess::ReturnSynchEventToPool(ReleaseFirst);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameValueObserverReentrantReplayOrderTest, "Game.Core.Listener.Observer.ReentrantReplayOrder",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证回调内订阅回放与再次写入均进入全局 FIFO 而不递归派发
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameValueObserverReentrantReplayOrderTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FValueObserver<int32> Observer(FName(TEXT("UnitTest.Observer.ReentrantReplayOrder")));
    TArray<FString> Events;
    TSharedPtr<FObserverSubscription> SecondSubscription;
    const TSharedRef<FObserverSubscription> FirstSubscription = Observer.Subscribe(
        [&Observer, &Events, &SecondSubscription](const int32& Value) {
            Events.Add(FString::Printf(TEXT("A%d.Begin"), Value));
            if (Value == 1) {
                SecondSubscription = Observer.SubscribeWithReplay([&Events](const int32& ReplayValue) {
                    Events.Add(FString::Printf(TEXT("B%d"), ReplayValue));
                });
                Events.Add(TEXT("A1.AfterSubscribe"));
                Observer.Set(2);
            }
            Events.Add(FString::Printf(TEXT("A%d.End"), Value));
        });

    Observer.Set(1);
    const FString ActualOrder = FString::Join(Events, TEXT("|"));
    const FString ExpectedOrder = TEXT("A1.Begin|A1.AfterSubscribe|A1.End|B1|A2.Begin|A2.End|B2");
    TestEqual(TEXT("重入写入与回放按全局队列顺序派发"), ActualOrder, ExpectedOrder);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameValueObserverOwnerLifecycleAndInitialValueTest,
    "Game.Core.Listener.Observer.OwnerLifecycleAndInitialValue",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证初始值构造、版本号、空回调过滤以及 UObject 宿主生命周期感知与惰性清理
 * @param Parameters 自动化测试参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameValueObserverOwnerLifecycleAndInitialValueTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FValueObserver<int32> Observer(FName(TEXT("UnitTest.Observer.OwnerLifecycle")), 42);
    TestEqual(TEXT("带初始值构造读取值正确"), Observer.Get(), 42);
    TestEqual(TEXT("初始版本号为 0"), Observer.GetVersion(), static_cast<uint32>(0));

    const TSharedRef<FObserverSubscription> NullSub = Observer.Subscribe(nullptr);
    TestFalse(TEXT("空回调订阅返回非活跃句柄"), NullSub->IsActive());

    const TSharedRef<FObserverSubscription> NullReplaySub = Observer.SubscribeWithReplay(nullptr);
    TestFalse(TEXT("空回调带回放订阅返回非活跃句柄"), NullReplaySub->IsActive());

    UGameInstance* Owner = NewObject<UGameInstance>();
    TestNotNull(TEXT("测试宿主对象有效创建"), Owner);

    int32 OwnerReceived = 0;
    const TSharedRef<FObserverSubscription> OwnerSub = Observer.SubscribeWithReplay(
        Owner,
        [&OwnerReceived](const int32& Value) {
            OwnerReceived = Value;
        }
    );

    TestTrue(TEXT("有效订阅返回活跃句柄"), OwnerSub->IsActive());
    TestEqual(TEXT("带有效 Owner 订阅立即收到初始回放"), OwnerReceived, 42);
    TestEqual(TEXT("活跃监听条目数为 1"), Observer.NumListeners(), 1);

    Observer.Set(88);
    TestEqual(TEXT("Owner 存活期间正常收到新值广播"), OwnerReceived, 88);
    TestEqual(TEXT("值提交后版本号递增为 1"), Observer.GetVersion(), static_cast<uint32>(1));

    Owner->MarkAsGarbage();
    TestFalse(TEXT("宿主标记垃圾回收后弱引用失效"), IsValid(Owner));

    const FValueObserver<int32>& ConstObserverBeforeSet = Observer;
    TestEqual(TEXT("const NumListeners 无 const_cast 即可实时排除过期宿主"), ConstObserverBeforeSet.NumListeners(), 0);
    TestFalse(TEXT("const HasListeners 在过期宿主后返回 false"), ConstObserverBeforeSet.HasListeners());

    Observer.Set(99);
    TestEqual(TEXT("宿主垃圾回收后回调被安全跳过"), OwnerReceived, 88);
    TestEqual(TEXT("Purge 自动清理失效监听条目总数归零"), Observer.NumListeners(), 0);

    OwnerSub->Reset();
    TestFalse(TEXT("句柄 Reset 后处于非活跃状态"), OwnerSub->IsActive());
    OwnerSub->Reset();
    TestFalse(TEXT("句柄重复 Reset 保证幂等安全"), OwnerSub->IsActive());

    TestFalse(TEXT("无订阅者时 HasListeners 为 false"), Observer.HasListeners());
    int32 UpdatedCount = 0;
    const TSharedRef<FObserverSubscription> ActiveSub = Observer.Subscribe([&UpdatedCount](const int32& NewVal) {
        UpdatedCount = NewVal;
    });
    TestTrue(TEXT("订阅后 HasListeners 为 true"), Observer.HasListeners());
    TestTrue(TEXT("GetSubscriptionId 大于 0"), ActiveSub->GetSubscriptionId() > 0);

    Observer.Update([](int32& Val) {
        Val += 100;
    });
    TestEqual(TEXT("Update 成功原位变换当前值"), Observer.Get(), 199);
    TestEqual(TEXT("Update 正常触发通知"), UpdatedCount, 199);

    const FValueObserver<int32>& ConstObserverRef = Observer;
    TestEqual(TEXT("const FValueObserver::NumListeners 可正常调用"), ConstObserverRef.NumListeners(), 1);
    TestTrue(TEXT("const FValueObserver::HasListeners 可正常调用"), ConstObserverRef.HasListeners());

    {
        FObserverSubscription EmptySub;
        FObserverSubscription MovedEmptySub(MoveTemp(EmptySub));
        TestFalse(TEXT("空 FObserverSubscription 移动构造后保持非活跃"), MovedEmptySub.IsActive());
        const TSharedRef<FObserverSubscription> TempActive = Observer.Subscribe([](const int32&) {});
        FObserverSubscription AssignTarget;
        AssignTarget = MoveTemp(*TempActive);
        TestTrue(TEXT("FObserverSubscription 移动赋值接管订阅"), AssignTarget.IsActive());
        TestFalse(TEXT("源订阅句柄移动后归零失活"), TempActive->IsActive());
        AssignTarget.Reset();
    }

    {
        TStrongObjectPtr<UGameInstance> ThreadOwner(NewObject<UGameInstance>(GetTransientPackage()));
        std::atomic<int32> CrossThreadVal{0};
        std::atomic<int32> WorkerSeenListeners{-1};
        const TSharedRef<FObserverSubscription> CrossSub = Observer.Subscribe(
            ThreadOwner.Get(),
            [&CrossThreadVal](const int32& NewVal) {
                if (IsInGameThread()) {
                    CrossThreadVal.store(NewVal, std::memory_order_release);
                }
            }
        );

        TFuture<void> WorkerFuture = Async(EAsyncExecution::Thread, [&Observer, &WorkerSeenListeners]() {
            WorkerSeenListeners.store(Observer.NumListeners(), std::memory_order_release);
            Observer.Set(777);
        });
        WorkerFuture.Wait();
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);

        TestTrue(TEXT("工作线程查询 NumListeners 成功"), WorkerSeenListeners.load(std::memory_order_acquire) >= 1);
        TestEqual(TEXT("工作线程 Set 通过主线程派发器安全通知 Owner"), CrossThreadVal.load(std::memory_order_acquire), 777);
        CrossSub->Reset();
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameObserverBaseConcurrentDestroyTest,
    "Game.Core.Listener.Observer.ConcurrentConfigDestroySafety",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FObserverBase 析构与后台线程高频配置开关广播并发时的零 UAF 安全性
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameObserverBaseConcurrentDestroyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    static const FName SharedObserverName(TEXT("UnitTest.Observer.ConcurrentDestroySafety"));
    static const FName EnableKey(TEXT("Listener.UnitTest.Observer.ConcurrentDestroySafety.Enabled"));

    FConfigRegistry::Get().RegisterConfig<bool>(EnableKey, true);
    std::atomic<bool> bStopWriter{false};
    std::atomic<int32> ToggleCount{0};

    TFuture<void> ConfigWriter = Async(EAsyncExecution::Thread, [&bStopWriter, &ToggleCount]() {
        bool bToggle = false;
        while (!bStopWriter.load(std::memory_order_acquire)) {
            bToggle = !bToggle;
            FConfigRegistry::Get().SetConfig<bool>(EnableKey, bToggle);
            ToggleCount.fetch_add(1, std::memory_order_relaxed);
        }
    });

    for (int32 Index = 0; Index < 200; ++Index) {
        FValueObserver<int32> TransientObserver(SharedObserverName, Index);
        TransientObserver.Set(Index + 1);
    }

    bStopWriter.store(true, std::memory_order_release);
    ConfigWriter.Wait();
    FConfigRegistry::Get().SetConfig<bool>(EnableKey, true);

    TestTrue(TEXT("并发配置开关写入至少执行了若干轮且零崩溃"), ToggleCount.load(std::memory_order_acquire) > 0);

    {
        static const FName SelfDestroyName(TEXT("UnitTest.Observer.SelfDestroyInCallback"));
        TUniquePtr<FValueObserver<int32>> ObserverPtr = MakeUnique<FValueObserver<int32>>(SelfDestroyName, 1);
        int32 ObservedVal = 0;
        const TSharedRef<FObserverSubscription> Sub = ObserverPtr->Subscribe([&ObserverPtr, &ObservedVal](const int32& NewVal) {
            ObservedVal = NewVal;
            ObserverPtr.Reset();
        });
        TestTrue(TEXT("右值 SetIfChanged 触发回调期间自毁 Observer 本身不发生 UAF"), ObserverPtr->SetIfChanged(99));
        TestEqual(TEXT("回调收到右值 99"), ObservedVal, 99);
        TestFalse(TEXT("自毁后原观察器指针已重置"), ObserverPtr.IsValid());

        FValueObserver<FString> MoveObserver(FName(TEXT("UnitTest.Observer.MoveValue")), TEXT("Init"));
        TestEqual(TEXT("GetObserverName 返回构造函数传入名称"), MoveObserver.GetObserverName(), FName(TEXT("UnitTest.Observer.MoveValue")));
        const TSharedRef<FObserverSubscription> ActiveSub = MoveObserver.Subscribe([](const FString&) {});
        TestTrue(TEXT("有效订阅守卫 explicit operator bool 为 true"), static_cast<bool>(ActiveSub.Get()));
        ActiveSub->Reset();
        TestFalse(TEXT("退订后订阅守卫 explicit operator bool 为 false"), static_cast<bool>(ActiveSub.Get()));
        const uint32 VersionBefore = MoveObserver.GetVersion();
        FString MovedPayload(TEXT("MovedNew"));
        TestTrue(TEXT("右值 SetIfChanged 变更成功"), MoveObserver.SetIfChanged(MoveTemp(MovedPayload)));
        TestEqual(TEXT("有效 SetIfChanged 后版本号递增 1"), MoveObserver.GetVersion(), VersionBefore + 1);
        TestFalse(TEXT("相等字符串右值 SetIfChanged 返回 false"), MoveObserver.SetIfChanged(FString(TEXT("MovedNew"))));
        TestEqual(TEXT("无变化 SetIfChanged 后版本号保持不变"), MoveObserver.GetVersion(), VersionBefore + 1);
        MoveObserver.Set(FString(TEXT("ForceOverwrite")));
        TestEqual(TEXT("右值 Set 覆盖后值正确"), MoveObserver.Get(), FString(TEXT("ForceOverwrite")));
        TestEqual(TEXT("右值 Set 覆盖后版本号再递增 1"), MoveObserver.GetVersion(), VersionBefore + 2);
    }

    {
        {
            FEnsureScope NamelessEnsure;
            FValueObserver<int32> NamelessObs(NAME_None, 99);
            TestEqual(TEXT("NAME_None 命名构造触发一次 ensure 告警"), NamelessEnsure.GetCount(), 1);
            TestEqual(TEXT("NAME_None 命名构造观察者保留初始值 99"), NamelessObs.Get(), 99);
        }

        FValueObserver<int32> FifoObserver(FName(TEXT("UnitTest.Observer.MixedThreadFifo")), 0, false);
        const int32 NoChange = 0;
        TestFalse(TEXT("左值 SetIfChanged 相等时返回 false"), FifoObserver.SetIfChanged(NoChange));
        const int32 FirstNew = 10;
        TestTrue(TEXT("左值 SetIfChanged 变更时返回 true"), FifoObserver.SetIfChanged(FirstNew));

        FConfigRegistry::Get().SetConfig<bool>(FName(TEXT("UnitTest.Observer.MixedThreadFifo.Enabled")), false);
        TestTrue(TEXT("bBindConfigSwitch=false 时观察者忽略同名配置开关变化仍保持启用"), FifoObserver.IsEnabled());

        TArray<int32> ReceivedOrder;
        const TSharedRef<FObserverSubscription> Sub = FifoObserver.Subscribe(
            [&ReceivedOrder](const int32& Val) {
                ReceivedOrder.Add(Val);
            }
        );

        TFuture<void> WorkerFuture = Async(EAsyncExecution::ThreadPool, [&FifoObserver]() {
            FifoObserver.Set(1);
        });
        WorkerFuture.Wait();
        FifoObserver.Set(2);

        FGameThreadTaskRunner::FlushInFlightTasks(2.0);
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);

        TestEqual(TEXT("混线程 FIFO 严格投递两次变更"), ReceivedOrder.Num(), 2);
        if (ReceivedOrder.Num() == 2) {
            TestEqual(TEXT("后台先提交的 Set(1) 先到达监听器"), ReceivedOrder[0], 1);
            TestEqual(TEXT("主线程后提交的 Set(2) 后到达监听器"), ReceivedOrder[1], 2);
        }

        const TSharedRef<FObserverSubscription> SubB = FifoObserver.Subscribe([](const int32&) {});
        FObserverSubscription MovedGuard = MoveTemp(*SubB);
        TestTrue(TEXT("移动后外层 FObserverSubscription 守卫处于激活态"), MovedGuard.IsActive());
        FObserverSubscription AnotherGuard = MoveTemp(*Sub);
        MovedGuard = MoveTemp(AnotherGuard);
        TestTrue(TEXT("移动赋值覆盖激活守卫后新守卫激活且原订阅已退订"), MovedGuard.IsActive());
        MovedGuard.Reset();
        TestFalse(TEXT("Reset 后移动赋值守卫非激活"), MovedGuard.IsActive());
    }

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
