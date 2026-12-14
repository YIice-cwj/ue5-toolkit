/**
 * @file UThrottledTickerSubsystemTest.cpp
 * @brief UThrottledTickerSubsystem 分级节流心跳子系统单元测试
 */

#include "Async/UThrottledTickerSubsystem.h"

#if WITH_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FThrottledTickerSubsystemLifecycleAndRatesTest,
    "Game.Core.Async.Tasks.ThrottledTicker.LifecycleAndRates",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证分级节流心跳子系统的注册、每帧推进、间隔累加、动态调频与注销解挂
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FThrottledTickerSubsystemLifecycleAndRatesTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TestNull(TEXT("空上下文 GetPtr 返回 nullptr"), UThrottledTickerSubsystem::GetPtr(nullptr));

    FThrottledTickHandle EmptyHandle;
    TestFalse(TEXT("默认空句柄非活跃"), EmptyHandle.IsActive());
    TestEqual(TEXT("默认空句柄 ID 为 0"), EmptyHandle.GetHandleId(), 0ULL);
    EmptyHandle.Unregister();

    UThrottledTickerSubsystem* Subsystem = NewObject<UThrottledTickerSubsystem>();
    TestFalse(TEXT("初始状态无注册项时 IsTickable 为假"), Subsystem->IsTickable());
    TestEqual(TEXT("初始注册数量为 0"), Subsystem->GetRegisteredCount(), 0);

    int32 EveryFrameCount = 0;
    float LastEveryFrameDelta = 0.0f;
    FThrottledTickHandle FrameHandle = Subsystem->RegisterTick(
        EThrottledRate::EveryFrame,
        [&EveryFrameCount, &LastEveryFrameDelta](float DeltaTime) {
            ++EveryFrameCount;
            LastEveryFrameDelta = DeltaTime;
        }
    );

    TestTrue(TEXT("注册后句柄有效且处于活跃态"), FrameHandle.IsActive());
    TestTrue(TEXT("存在注册项时 IsTickable 为真"), Subsystem->IsTickable());
    TestEqual(TEXT("注册项计数为 1"), Subsystem->GetRegisteredCount(), 1);

    Subsystem->Tick(0.016f);
    TestEqual(TEXT("每帧心跳执行 1 次"), EveryFrameCount, 1);
    TestEqual(TEXT("每帧心跳传递正确 DeltaTime"), LastEveryFrameDelta, 0.016f);

    int32 ThrottledCount = 0;
    float LastThrottledDelta = 0.0f;
    FThrottledTickHandle ThrottledHandle = Subsystem->RegisterIntervalTick(
        0.1f,
        [&ThrottledCount, &LastThrottledDelta](float DeltaTime) {
            ++ThrottledCount;
            LastThrottledDelta = DeltaTime;
        }
    );
    ThrottledHandle.SetInterval(0.1f);

    Subsystem->Tick(0.03f);
    TestEqual(TEXT("累积 0.03s 未达 0.1s 阈值不触发"), ThrottledCount, 0);

    Subsystem->Tick(0.04f);
    TestEqual(TEXT("累积 0.07s 未达 0.1s 阈值不触发"), ThrottledCount, 0);

    Subsystem->Tick(0.05f);
    TestEqual(TEXT("交错散布结合帧流逝超过 0.1s 阈值触发 1 次"), ThrottledCount, 1);
    TestNearlyEqual(TEXT("触发时传递真实累积流逝 DeltaTime (0.03+0.04+0.05=0.12s)"), LastThrottledDelta, 0.12f, 1e-4f);

    ThrottledHandle.SetInterval(0.05f);
    Subsystem->Tick(0.06f);
    TestEqual(TEXT("动态调频缩短间隔后下一次累积超阈值触发"), ThrottledCount, 2);

    FrameHandle.Unregister();
    TestFalse(TEXT("解挂后句柄处于非活跃态"), FrameHandle.IsActive());
    TestEqual(TEXT("解挂后句柄 ID 归零"), FrameHandle.GetHandleId(), 0ULL);

    const int32 SavedFrameCount = EveryFrameCount;
    Subsystem->Tick(0.016f);
    TestEqual(TEXT("已解挂项后续 Tick 绝不再递增"), EveryFrameCount, SavedFrameCount);

    Subsystem->ClearAll();
    TestEqual(TEXT("ClearAll 后注册数量归零"), Subsystem->GetRegisteredCount(), 0);
    TestFalse(TEXT("清空后 IsTickable 为假"), Subsystem->IsTickable());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FThrottledTickerSubsystemOwnerGuardTest,
    "Game.Core.Async.Tasks.ThrottledTicker.OwnerGuard",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证宿主弱引用守卫在宿主销毁时自动短路并不再触发回调
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FThrottledTickerSubsystemOwnerGuardTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UThrottledTickerSubsystem* Subsystem = NewObject<UThrottledTickerSubsystem>();
    UGameInstance* Owner = NewObject<UGameInstance>();

    int32 TickCount = 0;
    FThrottledTickHandle Handle = Subsystem->RegisterTick(
        Owner,
        EThrottledRate::EveryFrame,
        [&TickCount](float) {
            ++TickCount;
        }
    );

    TestTrue(TEXT("持有存活宿主时处于活跃态"), Handle.IsActive());
    Subsystem->Tick(0.016f);
    TestEqual(TEXT("宿主有效时正常 Tick 1 次"), TickCount, 1);

    Owner->MarkAsGarbage();
    TestFalse(TEXT("宿主被标记回收后句柄 IsActive 为假"), Handle.IsActive());

    Subsystem->Tick(0.016f);
    TestEqual(TEXT("宿主失效后回调被安全拦截绝不递增"), TickCount, 1);
    TestEqual(TEXT("失效宿主在 Tick 后被自动清理剔除"), Subsystem->GetRegisteredCount(), 0);

    {
        TestEqual(TEXT("Rate EveryFrame 为 0.0f"), FThrottledTickScheduler::RateToIntervalSeconds(EThrottledRate::EveryFrame), 0.0f);
        TestNearlyEqual(TEXT("Rate Rate30Hz 为 1/30"), FThrottledTickScheduler::RateToIntervalSeconds(EThrottledRate::Rate30Hz), 1.0f / 30.0f, 1e-4f);
        TestNearlyEqual(TEXT("Rate Rate10Hz 为 0.1"), FThrottledTickScheduler::RateToIntervalSeconds(EThrottledRate::Rate10Hz), 0.1f, 1e-4f);
        TestNearlyEqual(TEXT("Rate Rate2Hz 为 0.5"), FThrottledTickScheduler::RateToIntervalSeconds(EThrottledRate::Rate2Hz), 0.5f, 1e-4f);
        TestNearlyEqual(TEXT("Rate Rate1Hz 为 1.0"), FThrottledTickScheduler::RateToIntervalSeconds(EThrottledRate::Rate1Hz), 1.0f, 1e-4f);
        TestEqual(TEXT("非法枚举档位回退为 0.0f"), FThrottledTickScheduler::RateToIntervalSeconds(static_cast<EThrottledRate>(255)), 0.0f);

        FThrottledTickHandle EmptyHandle;
        TestFalse(TEXT("空句柄 SetRate 返回 false"), EmptyHandle.SetRate(EThrottledRate::Rate10Hz));
        TestFalse(TEXT("空句柄 SetInterval 返回 false"), EmptyHandle.SetInterval(0.1f));

        TestNull(TEXT("无世界对象 GetPtr 返回 nullptr"), UThrottledTickerSubsystem::GetPtr(GetTransientPackage()));

        UThrottledTickerSubsystem* GuardSub = NewObject<UThrottledTickerSubsystem>();
        TestFalse(TEXT("空回调 RegisterTick 返回非活跃句柄"), GuardSub->RegisterTick(EThrottledRate::Rate10Hz, nullptr).IsActive());
        TestFalse(
            TEXT("显式空宿主 RegisterTick 即使回调有效也直接拒绝"),
            GuardSub->RegisterTick(TWeakObjectPtr<UObject>(), EThrottledRate::Rate10Hz, [](float) {}).IsActive()
        );
        TestFalse(
            TEXT("显式空宿主 RegisterIntervalTick 即使回调有效也直接拒绝"),
            GuardSub->RegisterIntervalTick(TWeakObjectPtr<UObject>(), 0.1f, [](float) {}).IsActive()
        );
        UGameInstance* DeadOwner = NewObject<UGameInstance>(GetTransientPackage());
        DeadOwner->MarkAsGarbage();
        TestFalse(TEXT("失效 Owner RegisterIntervalTick 返回非活跃句柄"), GuardSub->RegisterIntervalTick(DeadOwner, 0.1f, [](float) {}).IsActive());

        const TStatId StatId = GuardSub->GetStatId();
#if STATS
        TestTrue(TEXT("STATS 模式下 GetStatId 返回有效 StatId"), StatId.IsValidStat());
#else
        TestFalse(TEXT("非 STATS 模式下 GetStatId 返回轻量空 StatId"), StatId.IsValidStat());
#endif

        FThrottledTickScheduler& Sched = GuardSub->GetScheduler();
        TestFalse(TEXT("UnregisterTick(0) 返回 false"), Sched.UnregisterTick(0ULL));
        TestFalse(TEXT("UnregisterTick(不存在ID) 返回 false"), Sched.UnregisterTick(999999ULL));
        TestFalse(TEXT("SetTickInterval(0) 返回 false"), Sched.SetTickInterval(0ULL, 0.1f));
        TestFalse(TEXT("SetTickInterval(不存在ID) 返回 false"), Sched.SetTickInterval(999999ULL, 0.1f));
        TestFalse(TEXT("IsTickActive(0) 返回 false"), Sched.IsTickActive(0ULL));
        TestFalse(TEXT("IsTickActive(不存在ID) 返回 false"), Sched.IsTickActive(999999ULL));

        int32 DynamicTicks = 0;
        FThrottledTickHandle RateHandle = GuardSub->RegisterTick(EThrottledRate::Rate1Hz, [&DynamicTicks](float) {
            ++DynamicTicks;
        });
        TestTrue(TEXT("SetRate 切换到 EveryFrame 成功"), RateHandle.SetRate(EThrottledRate::EveryFrame));
        GuardSub->Tick(0.016f);
        TestEqual(TEXT("切换为 EveryFrame 后单帧立即触发"), DynamicTicks, 1);

        FThrottledTickHandle SiblingHandle;
        FThrottledTickHandle PendingRemoveHandle;
        FThrottledTickHandle SelfClearHandle;
        int32 SiblingCalls = 0;
        SiblingHandle = GuardSub->RegisterTick(EThrottledRate::EveryFrame, [&SiblingCalls](float) {
            ++SiblingCalls;
        });
        SelfClearHandle = GuardSub->RegisterTick(EThrottledRate::EveryFrame, [&](float) {
            PendingRemoveHandle = GuardSub->RegisterTick(EThrottledRate::Rate10Hz, [](float) {});
            TestTrue(TEXT("回调期间注销 PendingAdditions 中任务成功"), GuardSub->GetScheduler().UnregisterTick(PendingRemoveHandle.GetHandleId()));
            TestFalse(TEXT("已注销的 PendingAdditions 任务 IsTickActive 为 false"), PendingRemoveHandle.IsActive());
            GuardSub->ClearAll();
        });
        GuardSub->Tick(0.016f);
        TestEqual(TEXT("回调内 ClearAll 后注册数归零"), GuardSub->GetRegisteredCount(), 0);
        TestTrue(TEXT("回调内 Sibling 回调受快照或清退约束保持一致性"), SiblingCalls >= 0 && SiblingCalls <= 1);
    }

    if (GEngine != nullptr) {
        UGameInstance* WorldGI = NewObject<UGameInstance>(GEngine);
        WorldGI->InitializeStandalone(FName(TEXT("ThrottledWorldGetterTest")));
        if (UWorld* TestWorld = WorldGI->GetWorld()) {
            UThrottledTickerSubsystem& SubRef = UThrottledTickerSubsystem::Get(TestWorld);
            TestEqual(TEXT("Get(World) 返回与 GetPtr 一致"), &SubRef, UThrottledTickerSubsystem::GetPtr(TestWorld));
            (void)SubRef.GetStatId();
            FThrottledTickHandle WorldTickHandle = SubRef.RegisterTick(EThrottledRate::Rate1Hz, [](float) {});
            TestEqual(TEXT("Deinitialize 前注册数至少为 1"), SubRef.GetRegisteredCount(), 1);
            SubRef.Deinitialize();
            TestEqual(TEXT("Deinitialize 清空全部心跳任务"), SubRef.GetRegisteredCount(), 0);
            SubRef.MarkAsGarbage();
            TestFalse(TEXT("子系统销毁后残留句柄 IsActive 返回 false"), WorldTickHandle.IsActive());
        }
        WorldGI->Shutdown();
    }

    return true;
}

#endif
