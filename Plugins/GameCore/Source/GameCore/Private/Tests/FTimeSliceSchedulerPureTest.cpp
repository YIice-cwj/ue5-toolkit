/**
 * @file FTimeSliceSchedulerPureTest.cpp
 * @brief 验证纯 C++ 算法核心脱离 UWorld/引擎驱动在纯控制台/线程环境下独立运行
 */

#include "Async/FTimeSliceScheduler.h"
#include "Async/FThrottledTickScheduler.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FTimeSliceSchedulerPureTest,
    "Game.Core.Async.Tasks.TimeSliceScheduler.PureCppExecution",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FTimeSliceScheduler 脱离 UWorld 独立步进与预算控制
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FTimeSliceSchedulerPureTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FTimeSliceScheduler Scheduler;
    double VirtualClock = 0.0;
    Scheduler.SetClockSource([&VirtualClock]() {
        return VirtualClock;
    });
    TestTrue(TEXT("初始状态为空"), Scheduler.IsEmpty());
    TestEqual(TEXT("初始待处理任务数为 0"), Scheduler.GetPendingTaskCount(), 0);

    int32 StepCounter = 0;
    const uint64 TaskId = Scheduler.EnqueueTask([&StepCounter, &VirtualClock]() -> bool {
        ++StepCounter;
        VirtualClock += 0.0002;
        return StepCounter < 3;
    });

    TestTrue(TEXT("任务成功入队且返回有效 ID"), TaskId > 0ULL);
    TestTrue(TEXT("任务处于活跃状态"), Scheduler.IsTaskActive(TaskId));
    TestFalse(TEXT("队列非空"), Scheduler.IsEmpty());
    TestEqual(TEXT("入队后 GetPendingTaskCount() 为 1"), Scheduler.GetPendingTaskCount(), 1);

    Scheduler.Step(0.00005);
    TestEqual(TEXT("首轮推进后计数器为 1"), StepCounter, 1);
    TestTrue(TEXT("尚有后续步骤，任务继续活跃"), Scheduler.IsTaskActive(TaskId));

    Scheduler.Step(0.00005);
    TestEqual(TEXT("第二轮推进后计数器为 2"), StepCounter, 2);

    Scheduler.Step(0.00005);
    TestEqual(TEXT("第三轮推进后计数器为 3 宣告完成"), StepCounter, 3);
    TestFalse(TEXT("任务完成后不再活跃"), Scheduler.IsTaskActive(TaskId));
    TestTrue(TEXT("队列恢复为空"), Scheduler.IsEmpty());

    int32 BatchSum = 0;
    bool bBatchCompleted = false;
    const uint64 BatchId = Scheduler.EnqueueBatch(
        5,
        [&BatchSum](int32 ItemIndex) {
            BatchSum += ItemIndex;
        },
        [&bBatchCompleted]() {
            bBatchCompleted = true;
        }
    );
    TestTrue(TEXT("无 Owner 纯 C++ 批处理成功入队"), BatchId > 0ULL);
    while (Scheduler.IsTaskActive(BatchId)) {
        Scheduler.Step(0.01);
    }
    TestTrue(TEXT("纯 C++ 批处理完成回调触发"), bBatchCompleted);
    TestEqual(TEXT("纯 C++ 批处理元素聚合结果正确 (0+1+2+3+4=10)"), BatchSum, 10);

    const uint64 NullOwnerTaskId = Scheduler.EnqueueTask(TWeakObjectPtr<UObject>(), []() -> bool {
        return false;
    });
    TestEqual(TEXT("传入显式空弱指针直接拒绝返回 0"), NullOwnerTaskId, 0ULL);

    bool bOwnerlessExecuted = false;
    const uint64 OwnerlessTaskId = Scheduler.EnqueueTask([&bOwnerlessExecuted]() -> bool {
        bOwnerlessExecuted = true;
        return false;
    });
    TestTrue(TEXT("无宿主重载 EnqueueTask 成功入队"), OwnerlessTaskId > 0ULL);
    Scheduler.Step(0.01);
    TestTrue(TEXT("无宿主重载任务正常执行完毕"), bOwnerlessExecuted);

    bool bIsEmptyAfterSelfCancel = false;
    int32 PendingCountAfterSelfCancel = -1;
    uint64 SelfCancelId = 0ULL;
    SelfCancelId = Scheduler.EnqueueTask([&]() -> bool {
        Scheduler.CancelTask(SelfCancelId);
        bIsEmptyAfterSelfCancel = Scheduler.IsEmpty();
        PendingCountAfterSelfCancel = Scheduler.GetPendingTaskCount();
        return true;
    });
    Scheduler.Step(0.01);
    TestEqual(TEXT("唯一执行中任务自取消后 GetPendingTaskCount 立即归 0"), PendingCountAfterSelfCancel, 0);
    TestTrue(TEXT("唯一执行中任务自取消后 IsEmpty 与 GetPendingTaskCount 一致返回 true"), bIsEmptyAfterSelfCancel);
    TestTrue(TEXT("Step 结束后队列保持为空"), Scheduler.IsEmpty());

    {
        TestEqual(TEXT("无效 FOwnerValidator 入队返回 0"), Scheduler.EnqueueTask([]() { return false; }, []() { return false; }), 0ULL);
        TestEqual(TEXT("空回调 EnqueueBatch 返回 0"), Scheduler.EnqueueBatch(3, nullptr, nullptr), 0ULL);
        bool bNegativeBatchComplete = false;
        TestEqual(TEXT("非正数量 EnqueueBatch 触发完成并返回 0"), Scheduler.EnqueueBatch(0, [](int32) {}, [&bNegativeBatchComplete]() { bNegativeBatchComplete = true; }), 0ULL);
        TestTrue(TEXT("非正数量 EnqueueBatch 完成回调触发"), bNegativeBatchComplete);

        FTimeSliceScheduler GuardedScheduler;
        double GuardClock = 0.0;
        GuardedScheduler.SetClockSource([&GuardClock]() {
            GuardClock += 0.01;
            return GuardClock;
        });
        bool bGuardedOwnerAlive = true;
        TestTrue(
            TEXT("已过期宿主任务带自定义时间预算入队成功"),
            GuardedScheduler.EnqueueTask([&bGuardedOwnerAlive]() { return bGuardedOwnerAlive; }, []() { return true; }) > 0ULL
        );
        bGuardedOwnerAlive = false;
        GuardedScheduler.Step(0.005);
        TestTrue(TEXT("跳过已过期宿主任务且超出预算后跳出循环并完成清理"), GuardedScheduler.IsEmpty());

        FTimeSliceScheduler CompactionScheduler;
        uint64 TaskA = CompactionScheduler.EnqueueTask([]() { return false; });
        uint64 TaskB = CompactionScheduler.EnqueueTask([]() { return false; });
        TestFalse(TEXT("IsTaskActive(0) 返回 false"), CompactionScheduler.IsTaskActive(0ULL));
        TestTrue(TEXT("CancelTask 非队头 TaskB 成功"), CompactionScheduler.CancelTask(TaskB));
        TestFalse(TEXT("被取消的 TaskB 不再活跃"), CompactionScheduler.IsTaskActive(TaskB));
        TestTrue(TEXT("队头 TaskA 依然活跃"), CompactionScheduler.IsTaskActive(TaskA));

        uint64 SelfClearId = 0ULL;
        bool bActiveAfterSelfClear = true;
        SelfClearId = CompactionScheduler.EnqueueTask([&CompactionScheduler, &SelfClearId, &bActiveAfterSelfClear]() {
            CompactionScheduler.ClearAllTasks();
            bActiveAfterSelfClear = CompactionScheduler.IsTaskActive(SelfClearId);
            return true;
        });
        CompactionScheduler.Step(1.0);
        TestFalse(TEXT("回调内 ClearAllTasks 后当前任务 IsTaskActive 为 false"), bActiveAfterSelfClear);
        TestTrue(TEXT("ClearAllTasks 后队列保持空"), CompactionScheduler.IsEmpty());

        FTimeSliceScheduler BulkScheduler;
        BulkScheduler.SetFrameBudgetMilliseconds(1000.0);
        for (int32 Idx = 0; Idx < 40; ++Idx) {
            const uint64 Id = BulkScheduler.EnqueueTask([]() { return false; });
            if (Idx < 36) {
                TestTrue(TEXT("批量入队任务成功"), Id > 0ULL);
            }
        }
        BulkScheduler.Step(1.0);
        TestTrue(TEXT("40 项队列步进触发 QueueHeadIndex>=32 紧缩并全部执行完毕"), BulkScheduler.IsEmpty());
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FThrottledTickSchedulerPureTest,
    "Game.Core.Async.Tasks.ThrottledTickScheduler.PureCppExecution",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FThrottledTickScheduler 脱离 UWorld 独立频率分级与交错心跳推进
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FThrottledTickSchedulerPureTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler Scheduler;
    TestTrue(TEXT("初始状态为空"), Scheduler.IsEmpty());
    TestEqual(TEXT("初始注册数为 0"), Scheduler.GetRegisteredCount(), 0);

    int32 TickCount = 0;
    float LastDelta = 0.0f;
    const uint64 HandleId = Scheduler.RegisterIntervalTick(
        0.1f,
        [&TickCount, &LastDelta](float DeltaTime) {
            ++TickCount;
            LastDelta = DeltaTime;
        }
    );

    TestTrue(TEXT("心跳成功注册"), HandleId > 0ULL);
    TestTrue(TEXT("心跳任务活跃"), Scheduler.IsTickActive(HandleId));
    TestEqual(TEXT("当前注册数为 1"), Scheduler.GetRegisteredCount(), 1);

    Scheduler.Tick(0.02f);
    TestEqual(TEXT("流逝未达 0.1s 时未触发"), TickCount, 0);

    Scheduler.Tick(0.1f);
    TestEqual(TEXT("达到间隔后触发 1 次"), TickCount, 1);
    TestTrue(TEXT("回调接收实际累积流逝时间"), LastDelta >= 0.1f);

    TestTrue(TEXT("注销心跳成功"), Scheduler.UnregisterTick(HandleId));
    TestFalse(TEXT("注销后非活跃"), Scheduler.IsTickActive(HandleId));
    TestEqual(TEXT("注销后注册数归零"), Scheduler.GetRegisteredCount(), 0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FThrottledTickSchedulerSetIntervalTest,
    "Game.Core.Async.Tasks.ThrottledTickScheduler.SetIntervalPhasePreservation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 SetTickInterval 传入相同间隔时保留相位、修改间隔时生效
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FThrottledTickSchedulerSetIntervalTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler Scheduler;
    int32 TickCount = 0;
    const uint64 HandleId = Scheduler.RegisterIntervalTick(
        0.1f,
        [&TickCount](float) {
            ++TickCount;
        }
    );
    TestTrue(TEXT("注册成功"), HandleId > 0ULL);

    Scheduler.Tick(0.08f);
    TestEqual(TEXT("尚未达到 0.1s，TickCount 应为 0"), TickCount, 0);

    TestTrue(TEXT("设置相同间隔成功"), Scheduler.SetTickInterval(HandleId, 0.1f));

    Scheduler.Tick(0.03f);
    TestEqual(TEXT("保持相位后推进达到间隔，TickCount 应为 1"), TickCount, 1);

    TestTrue(TEXT("设置缩短间隔成功"), Scheduler.SetTickInterval(HandleId, 0.05f));
    Scheduler.Tick(0.06f);
    TestEqual(TEXT("缩短间隔后推进达到新间隔，TickCount 应为 2"), TickCount, 2);

    const uint64 ExpiredOwnerHandle = Scheduler.RegisterIntervalTick(
        []() { return false; },
        0.05f,
        [](float) {}
    );
    TestEqual(TEXT("已失效 FOwnerValidator 注册时立即拒绝并返回 0"), ExpiredOwnerHandle, 0ULL);

    uint64 ReentrantNewHandle = 0ULL;
    bool bSetIntervalOnPendingSucceeded = false;
    bool bIsEmptyWhilePendingOnly = true;
    int32 PendingTaskTickCount = 0;
    uint64 OuterHandle = 0ULL;
    OuterHandle = Scheduler.RegisterIntervalTick(
        0.0f,
        [&](float) {
            Scheduler.UnregisterTick(OuterHandle);
            Scheduler.UnregisterTick(HandleId);
            ReentrantNewHandle = Scheduler.RegisterIntervalTick(
                0.2f,
                [&PendingTaskTickCount](float) {
                    ++PendingTaskTickCount;
                }
            );
            bIsEmptyWhilePendingOnly = Scheduler.IsEmpty();
            bSetIntervalOnPendingSucceeded = Scheduler.SetTickInterval(ReentrantNewHandle, 0.01f);
        }
    );
    Scheduler.Tick(0.01f);
    TestFalse(TEXT("仅 PendingAdditions 存在活跃任务时 IsEmpty 必须返回 false"), bIsEmptyWhilePendingOnly);
    TestTrue(TEXT("对处于 PendingAdditions 中的任务调用 SetTickInterval 必须成功"), bSetIntervalOnPendingSucceeded);
    Scheduler.Tick(0.02f);
    TestEqual(TEXT("PendingAdditions 中被缩短间隔为 0.01s 的任务在下一帧正常触发"), PendingTaskTickCount, 1);

    {
        FTimeSliceScheduler CompactSched;
        double CompactClock = 0.0;
        CompactSched.SetClockSource([&CompactClock]() { return CompactClock; });

        TArray<uint64> TaskIds;
        int32 CompactExecuted = 0;
        for (int32 Idx = 0; Idx < 40; ++Idx) {
            TaskIds.Add(CompactSched.EnqueueTask([&CompactExecuted, &CompactClock]() {
                ++CompactExecuted;
                CompactClock += 0.00001;
                return false;
            }));
        }
        TestTrue(TEXT("取消队首 TaskIds[0] 成功"), CompactSched.CancelTask(TaskIds[0]));
        TestTrue(TEXT("取消队中 TaskIds[20] 成功"), CompactSched.CancelTask(TaskIds[20]));
        CompactSched.Step(1.0);
        TestEqual(TEXT("40 任务取消 2 个并压缩队列后精确执行 38 次"), CompactExecuted, 38);
        TestTrue(TEXT("队列压缩清空后 IsEmpty 为 true"), CompactSched.IsEmpty());

        bool bReentrantStepAttempted = false;
        CompactSched.EnqueueTask([&CompactSched, &bReentrantStepAttempted]() {
            CompactSched.Step(0.01);
            bReentrantStepAttempted = true;
            return false;
        });
        CompactSched.Step(0.01);
        TestTrue(TEXT("Step 重入防重安全返回"), bReentrantStepAttempted);

        TestEqual(TEXT("空步进 EnqueueTask 返回 0"), CompactSched.EnqueueTask(nullptr), 0ULL);
        TestEqual(TEXT("带校验器空步进 EnqueueTask 返回 0"), CompactSched.EnqueueTask([]() { return true; }, nullptr), 0ULL);
        TestEqual(TEXT("带 UObject 宿主空步进 EnqueueTask 返回 0"), CompactSched.EnqueueTask(TWeakObjectPtr<UObject>(), nullptr), 0ULL);
        TestEqual(TEXT("空步进 EnqueueBatch 返回 0"), CompactSched.EnqueueBatch(8, nullptr), 0ULL);

        uint64 SelfInspectId = 0ULL;
        bool bActiveWhileRunning = false;
        bool bActiveAfterSelfCancel = true;
        SelfInspectId = CompactSched.EnqueueTask([&CompactSched, &SelfInspectId, &bActiveWhileRunning, &bActiveAfterSelfCancel]() {
            bActiveWhileRunning = CompactSched.IsTaskActive(SelfInspectId);
            CompactSched.CancelTask(SelfInspectId);
            bActiveAfterSelfCancel = CompactSched.IsTaskActive(SelfInspectId);
            return true;
        });
        CompactSched.Step(1.0);
        TestTrue(TEXT("正在执行中的任务 IsTaskActive 返回 true"), bActiveWhileRunning);
        TestFalse(TEXT("执行中自我取消后 IsTaskActive 返回 false"), bActiveAfterSelfCancel);

        FThrottledTickScheduler NullTickSched;
        NullTickSched.Tick(0.01f);
        TestEqual(TEXT("RegisterIntervalTick 空回调返回 0"), NullTickSched.RegisterIntervalTick(0.1f, nullptr), 0ULL);
        TestEqual(TEXT("RegisterIntervalTick 带校验器空回调返回 0"), NullTickSched.RegisterIntervalTick([]() { return true; }, 0.1f, nullptr), 0ULL);
        TestEqual(TEXT("RegisterIntervalTick 空 UObject 宿主返回 0"), NullTickSched.RegisterIntervalTick(TWeakObjectPtr<UObject>(), 0.1f, [](float) {}), 0ULL);
        TestEqual(TEXT("RegisterIntervalTick UObject 重载空回调返回 0"), NullTickSched.RegisterIntervalTick(TWeakObjectPtr<UObject>(), 0.1f, nullptr), 0ULL);
        uint64 VictimTickId = 0ULL;
        bool bVictimRanAfterUnregister = false;
        NullTickSched.RegisterIntervalTick(0.0f, [&](float) {
            NullTickSched.UnregisterTick(VictimTickId);
        });
        VictimTickId = NullTickSched.RegisterIntervalTick(0.0f, [&](float) {
            bVictimRanAfterUnregister = true;
        });
        NullTickSched.Tick(0.01f);
        TestFalse(TEXT("同帧前置任务注销后置任务时后续条目被安全跳过"), bVictimRanAfterUnregister);
        NullTickSched.ClearAll();
        uint64 PendingAddedId = 0ULL;
        bool bPendingActiveInsideTick = false;
        int32 CountInsideTick = 0;
        NullTickSched.RegisterIntervalTick(0.0f, [&](float) {
            PendingAddedId = NullTickSched.RegisterIntervalTick(1.0f, [](float) {});
            bPendingActiveInsideTick = NullTickSched.IsTickActive(PendingAddedId);
            CountInsideTick = NullTickSched.GetRegisteredCount();
        });
        NullTickSched.Tick(0.01f);
        TestTrue(TEXT("PendingAdditions 中尚未合入主队列的新增任务 IsTickActive 返回 true"), bPendingActiveInsideTick);
        TestEqual(TEXT("迭代期间 GetRegisteredCount 同时统计主队列与 PendingAdditions"), CountInsideTick, 2);
        TestFalse(TEXT("UnregisterTick 未知句柄返回 false"), NullTickSched.UnregisterTick(999999ULL));
    }

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
