/**
 * @file InputContextStackTest.cpp
 * @brief FInputContextStack 纯策略内核全分支自动化单元测试
 */

#include "Context/FInputContextStack.h"

#if WITH_AUTOMATION_TESTS

#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputContextStackPolicyTest,
    "Game.Input.Context.StackPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 IMC 分层上下文栈的引用计数聚合、优先级升降、层屏障挂起与代际句柄幂等释放
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputContextStackPolicyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FInputContextStack Stack;

    FInputContextRequest InvalidRequest;
    InvalidRequest.ContextKey = 0u;
    const FInputContextHandle InvalidHandle = Stack.Acquire(InvalidRequest);
    TestFalse(TEXT("ContextKey 为 0 时返回无效句柄"), InvalidHandle.IsValid());
    TestFalse(TEXT("释放无效句柄返回 false"), Stack.Release(FInputContextHandle()));
    TestFalse(TEXT("校验无效句柄活跃态返回 false"), Stack.IsHandleActive(FInputContextHandle()));
    TestFalse(TEXT("无层屏障时 HasActiveLayerSuspend 返回 false"), Stack.HasActiveLayerSuspend());
    TestEqual(TEXT("无层屏障时最大屏蔽层返回 MIN_int32"), Stack.GetMaxSuspendedLayer(), MIN_int32);
    TestEqual(TEXT("空栈有效集合为空"), Stack.BuildEffectiveSet().Num(), 0);
    TestEqual(TEXT("ContextKey 为 0 时 GetContextKeyLeaseCount 返回 0"), Stack.GetContextKeyLeaseCount(0u), 0);
    TestEqual(TEXT("空栈 GetContextKeyLeaseCount(1) 返回 0"), Stack.GetContextKeyLeaseCount(1u), 0);

    const FInputContextHandle Key1Base = Stack.Acquire(FInputContextRequest{
        1u,
        ToInputContextLayerPriority(EGameInputContextLayer::BaseGameplay),
        0,
        TEXT("BaseOwner")
    });
    const FInputContextHandle Key1Combat = Stack.Acquire(FInputContextRequest{
        1u,
        ToInputContextLayerPriority(EGameInputContextLayer::CombatOverride),
        25,
        TEXT("CombatOwner")
    });
    const FInputContextHandle Key2Menu = Stack.Acquire(FInputContextRequest{
        2u,
        ToInputContextLayerPriority(EGameInputContextLayer::UIMenu),
        0,
        TEXT("MenuOwner")
    });

    TestTrue(TEXT("Key1Base 句柄有效"), Stack.IsHandleActive(Key1Base));
    TestEqual(TEXT("当前活跃租约总数应为 3"), Stack.GetActiveLeaseCount(), 3);
    TestEqual(TEXT("Key1 的 GetContextKeyLeaseCount 应为 2"), Stack.GetContextKeyLeaseCount(1u), 2);
    TestEqual(TEXT("未登记 Key99 的 GetContextKeyLeaseCount 应为 0"), Stack.GetContextKeyLeaseCount(99u), 0);

    TArray<FInputContextEffectiveEntry> Effective = Stack.BuildEffectiveSet();
    TestEqual(TEXT("聚合后应包含 2 个独立 ContextKey"), Effective.Num(), 2);
    TestEqual(TEXT("优先级最高项应为 Key2 (300)"), Effective[0].ContextKey, 2u);
    TestEqual(TEXT("Key2 有效优先级应为 300"), Effective[0].EffectivePriority, 300);
    TestEqual(TEXT("次高项应为 Key1 (225)"), Effective[1].ContextKey, 1u);
    TestEqual(TEXT("Key1 有效优先级取高租约 225"), Effective[1].EffectivePriority, 225);
    TestEqual(TEXT("Key1 活跃引用计数应为 2"), Effective[1].ActiveRefCount, 2);
    TestEqual(TEXT("Key1 主导诊断名应为 CombatOwner"), Effective[1].TopDebugOwner, FName(TEXT("CombatOwner")));
    TestFalse(TEXT("未挂起时 bSuspended 应为 false"), Effective[1].bSuspended);

    TestTrue(TEXT("释放 Key1Combat 成功"), Stack.Release(Key1Combat));
    TestFalse(TEXT("重复释放 Key1Combat 幂等返回 false"), Stack.Release(Key1Combat));
    TestFalse(TEXT("已释放句柄活跃校验为 false"), Stack.IsHandleActive(Key1Combat));

    Effective = Stack.BuildEffectiveSet();
    TestEqual(TEXT("释放高优先级租约后 Key1 回落至 Base (0)"), Effective[1].EffectivePriority, 0);
    TestEqual(TEXT("Key1 活跃引用计数回落至 1"), Effective[1].ActiveRefCount, 1);

    const FInputLayerSuspendHandle SuspendLow = Stack.SuspendLayersUpTo(
        ToInputContextLayerPriority(EGameInputContextLayer::CombatOverride)
    );
    const FInputLayerSuspendHandle SuspendMenu = Stack.SuspendLayersUpTo(
        ToInputContextLayerPriority(EGameInputContextLayer::UIMenu)
    );
    TestTrue(TEXT("SuspendLow 有效"), Stack.IsSuspendHandleActive(SuspendLow));
    TestTrue(TEXT("HasActiveLayerSuspend 返回 true"), Stack.HasActiveLayerSuspend());
    TestEqual(TEXT("重叠屏障取最大屏蔽阈值 300"), Stack.GetMaxSuspendedLayer(), 300);

    Effective = Stack.BuildEffectiveSet();
    TestEqual(TEXT("全部租约被 300 阈值屏蔽后条目数仍为 2"), Effective.Num(), 2);
    TestTrue(TEXT("Key1 标记为已挂起"), Effective[0].bSuspended);
    TestTrue(TEXT("Key2 标记为已挂起"), Effective[1].bSuspended);
    TestEqual(TEXT("Key2 TotalRefCount 仍保留 1"), Effective[1].TotalRefCount, 1);
    TestEqual(TEXT("Key2 ActiveRefCount 为 0"), Effective[1].ActiveRefCount, 0);

    TestTrue(TEXT("解除 SuspendMenu 成功"), Stack.ReleaseLayerSuspend(SuspendMenu));
    TestFalse(TEXT("重复解除 SuspendMenu 返回 false"), Stack.ReleaseLayerSuspend(SuspendMenu));
    TestFalse(TEXT("无效层屏障句柄返回 false"), Stack.ReleaseLayerSuspend(FInputLayerSuspendHandle()));
    TestFalse(TEXT("无效层屏障句柄校验返回 false"), Stack.IsSuspendHandleActive(FInputLayerSuspendHandle()));
    TestFalse(TEXT("越界层屏障句柄释放返回 false"), Stack.ReleaseLayerSuspend(FInputLayerSuspendHandle(999u, 1u)));
    TestFalse(TEXT("越界层屏障句柄校验返回 false"), Stack.IsSuspendHandleActive(FInputLayerSuspendHandle(999u, 1u)));
    TestFalse(TEXT("越界上下文句柄释放返回 false"), Stack.Release(FInputContextHandle(999u, 1u)));
    TestFalse(TEXT("越界上下文句柄校验返回 false"), Stack.IsHandleActive(FInputContextHandle(999u, 1u)));
    TestEqual(TEXT("剩余 SuspendLow 阈值回落至 200"), Stack.GetMaxSuspendedLayer(), 200);

    const FInputContextHandle Key1Combat2 = Stack.Acquire(FInputContextRequest{
        1u,
        ToInputContextLayerPriority(EGameInputContextLayer::CombatOverride),
        10,
        TEXT("CombatWhileSuspended")
    });
    TestTrue(TEXT("屏蔽期间可正常登记新租约"), Stack.IsHandleActive(Key1Combat2));
    TestTrue(TEXT("清理屏蔽期间登记的租约"), Stack.Release(Key1Combat2));

    Effective = Stack.BuildEffectiveSet();
    TestFalse(TEXT("Key2 (300) 恢复活跃"), Effective[0].bSuspended);
    TestEqual(TEXT("Key2 位于首位"), Effective[0].ContextKey, 2u);
    TestTrue(TEXT("Key1 (0) 仍处于 200 屏蔽之下"), Effective[1].bSuspended);

    TestTrue(TEXT("解除 SuspendLow 成功"), Stack.ReleaseLayerSuspend(SuspendLow));
    TestFalse(TEXT("所有层屏障解除"), Stack.HasActiveLayerSuspend());

    Effective = Stack.BuildEffectiveSet();
    TestFalse(TEXT("Key1 无损恢复活跃"), Effective[1].bSuspended);

    {
        FInputContextStack TieBreakStack;
        const FInputContextHandle TieKey2 = TieBreakStack.Acquire(FInputContextRequest{ 2u, 100, 0, TEXT("TieKey2") });
        const FInputContextHandle TieKey1 = TieBreakStack.Acquire(FInputContextRequest{ 1u, 100, 0, TEXT("TieKey1") });
        const TArray<FInputContextEffectiveEntry> TieSet = TieBreakStack.BuildEffectiveSet();
        TestEqual(TEXT("同有效优先级时 ContextKey 升序排列（Key1 在前）"), TieSet[0].ContextKey, 1u);
        TestEqual(TEXT("同有效优先级时 ContextKey 升序排列（Key2 在后）"), TieSet[1].ContextKey, 2u);

        const FInputContextHandle Key1Active = TieBreakStack.Acquire(FInputContextRequest{ 1u, 300, 0, TEXT("ActiveHighLayer") });
        const FInputContextHandle Key1BlockedHigher = TieBreakStack.Acquire(FInputContextRequest{ 1u, 100, 500, TEXT("BlockedHigherCombined") });
        const FInputLayerSuspendHandle BlockCombat = TieBreakStack.SuspendLayersUpTo(200);
        const TArray<FInputContextEffectiveEntry> MixedSet = TieBreakStack.BuildEffectiveSet();
        TestEqual(TEXT("活跃租约胜出时首位为 Key1"), MixedSet[0].ContextKey, 1u);
        TestFalse(TEXT("存在未屏蔽租约时 Key1 bSuspended 为 false"), MixedSet[0].bSuspended);
        TestEqual(TEXT("未屏蔽租约主导时有效优先级为 300"), MixedSet[0].EffectivePriority, 300);
        TestEqual(TEXT("存在未屏蔽租约时 TopDebugOwner 取未屏蔽胜出者"), MixedSet[0].TopDebugOwner, FName(TEXT("ActiveHighLayer")));

        TieBreakStack.Release(Key1Active);
        const TArray<FInputContextEffectiveEntry> AllBlockedSet = TieBreakStack.BuildEffectiveSet();
        TestEqual(TEXT("全部租约屏蔽后按合并优先级排序首位仍为 Key1"), AllBlockedSet[0].ContextKey, 1u);
        TestTrue(TEXT("全部租约屏蔽后 Key1 bSuspended 为 true"), AllBlockedSet[0].bSuspended);
        TestEqual(TEXT("全部租约屏蔽后 EffectivePriority 取合并最高 600"), AllBlockedSet[0].EffectivePriority, 600);
        TestEqual(TEXT("全部租约屏蔽后 TopDebugOwner 回落至最高优先级被屏蔽租约"), AllBlockedSet[0].TopDebugOwner, FName(TEXT("BlockedHigherCombined")));

        TieBreakStack.Release(Key1BlockedHigher);
        TieBreakStack.Release(TieKey1);
        TieBreakStack.Release(TieKey2);
        TieBreakStack.ReleaseLayerSuspend(BlockCombat);
    }

    TestEqual(
        TEXT("非法层枚举 ToInputContextLayerPriority 回落 0"),
        ToInputContextLayerPriority(static_cast<EGameInputContextLayer>(255)),
        0
    );

    const FInputContextHandle ReusedHandle = Stack.Acquire(FInputContextRequest{ 3u, 50, 0, TEXT("Reuse") });
    TestTrue(TEXT("槽位复用后生成新代际句柄"), ReusedHandle.IsValid());
    TestFalse(TEXT("旧 Key1Combat 代际句柄不可误判新槽位"), Stack.IsHandleActive(Key1Combat));

    Stack.Reset();
    TestEqual(TEXT("Reset 后租约归零"), Stack.GetActiveLeaseCount(), 0);
    TestEqual(TEXT("Reset 后有效集合为空"), Stack.BuildEffectiveSet().Num(), 0);
    TestFalse(TEXT("TSlotMap Reset 后旧复用句柄自动代际失效"), Stack.IsHandleActive(ReusedHandle));

    TArray<FInputContextHandle> BenchHandles;
    for (uint32 KeyIdx = 1u; KeyIdx <= 8u; ++KeyIdx) {
        BenchHandles.Add(Stack.Acquire(FInputContextRequest{ KeyIdx, 100, static_cast<int32>(KeyIdx), TEXT("Bench") }));
    }
    const double BenchStart = FPlatformTime::Seconds();
    int32 AggregateSum = 0;
    for (int32 Iter = 0; Iter < 1000; ++Iter) {
        AggregateSum += Stack.BuildEffectiveSet().Num();
    }
    const double BenchElapsed = FPlatformTime::Seconds() - BenchStart;
    TestEqual(TEXT("微基准累计有效条目总数一致"), AggregateSum, 8000);
    TestTrue(TEXT("1000 次 8-IMC BuildEffectiveSet 应在 50ms 内完成"), BenchElapsed < 0.05);
    return true;
}

#endif
