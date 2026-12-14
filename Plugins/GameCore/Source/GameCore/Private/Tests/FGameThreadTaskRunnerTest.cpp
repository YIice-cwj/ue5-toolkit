/**
 * @file FGameThreadTaskRunnerTest.cpp
 * @brief 异步任务调度与主线程续体工具自动化测试，Shipping 构建自动剔除
 */

#include "Async/FGameThreadTaskRunner.h"
#include "Async/FCancellationTokenSource.h"

#if WITH_AUTOMATION_TESTS

#include "Async/Async.h"
#include "Async/TaskGraphInterfaces.h"
#include "Engine/GameInstance.h"
#include "HAL/Event.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTaskRunnerBasicContinuationTest, "Game.Core.Async.Tasks.TaskRunner.BasicContinuation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证异步工作线程计算与主线程续体结果投递
 * @param Parameters 自动化框架参数（未使用）
 * @return 断言全部通过返回 true
 */
bool FGameTaskRunnerBasicContinuationTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* Owner = NewObject<UGameInstance>();
    TestNotNull(TEXT("测试宿主对象有效"), Owner);
    if (!Owner) {
        return false;
    }

    FEvent* ContinuationDoneEvent = FPlatformProcess::GetSynchEventFromPool(false);
    std::atomic<bool> bContinuationExecutedOnGameThread{false};
    std::atomic<int32> ReceivedResult{0};

    FGameThreadTaskRunner::Run(
        Owner,
        [Owner, ContinuationDoneEvent, &bContinuationExecutedOnGameThread, &ReceivedResult]() {
            const int32 Result = 42;
            FGameThreadTaskRunner::RunOnGameThread(
                Owner,
                [ContinuationDoneEvent, &bContinuationExecutedOnGameThread, &ReceivedResult, Result]() {
                    bContinuationExecutedOnGameThread.store(IsInGameThread());
                    ReceivedResult.store(Result);
                    ContinuationDoneEvent->Trigger();
                }
            );
        }
    );

    bool bDone = false;
    for (int32 Iter = 0; Iter < 1000; ++Iter) {
        FPlatformProcess::Yield();
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        if (ContinuationDoneEvent->Wait(5)) {
            bDone = true;
            break;
        }
    }

    TestTrue(TEXT("续体在合理时间内执行完毕"), bDone);
    TestTrue(TEXT("续体必须运行在 GameThread 主线程"), bContinuationExecutedOnGameThread.load());
    TestEqual(TEXT("续体接收的后台计算结果正确"), ReceivedResult.load(), 42);

    FPlatformProcess::ReturnSynchEventToPool(ContinuationDoneEvent);
    Owner->MarkAsGarbage();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTaskRunnerVoidContinuationTest, "Game.Core.Async.Tasks.TaskRunner.VoidContinuation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证无返回值后台任务与主线程续体执行流程
 * @param Parameters 自动化框架参数（未使用）
 * @return 断言全部通过返回 true
 */
bool FGameTaskRunnerVoidContinuationTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* Owner = NewObject<UGameInstance>();
    TestNotNull(TEXT("测试宿主对象有效"), Owner);
    if (!Owner) {
        return false;
    }

    FEvent* ContinuationDoneEvent = FPlatformProcess::GetSynchEventFromPool(false);
    std::atomic<bool> bBackgroundRan{false};
    std::atomic<bool> bContinuationRanOnGameThread{false};

    FGameThreadTaskRunner::Run(
        FCancellationToken::None(),
        [ContinuationDoneEvent, &bBackgroundRan, &bContinuationRanOnGameThread]() {
            bBackgroundRan.store(true);
            FGameThreadTaskRunner::RunOnGameThread([ContinuationDoneEvent, &bContinuationRanOnGameThread]() {
                bContinuationRanOnGameThread.store(IsInGameThread());
                ContinuationDoneEvent->Trigger();
            });
        }
    );

    bool bDone = false;
    for (int32 Iter = 0; Iter < 1000; ++Iter) {
        FPlatformProcess::Yield();
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        if (ContinuationDoneEvent->Wait(5)) {
            bDone = true;
            break;
        }
    }

    TestTrue(TEXT("续体在合理时间内执行完毕"), bDone);
    TestTrue(TEXT("后台任务已执行"), bBackgroundRan.load());
    TestTrue(TEXT("主线程续体已在 GameThread 执行"), bContinuationRanOnGameThread.load());

    FPlatformProcess::ReturnSynchEventToPool(ContinuationDoneEvent);
    Owner->MarkAsGarbage();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTaskRunnerInvalidOwnerTest, "Game.Core.Async.Tasks.TaskRunner.InvalidOwner",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证宿主对象失效时后台任务与主线程续体自动短路静默丢弃
 * @param Parameters 自动化框架参数（未使用）
 * @return 断言全部通过返回 true
 */
bool FGameTaskRunnerInvalidOwnerTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* Owner = NewObject<UGameInstance>();
    Owner->MarkAsGarbage();

    std::atomic<bool> bBackgroundExecuted{false};
    std::atomic<bool> bGameThreadExecuted{false};

    FGameThreadTaskRunner::Run(Owner, [&bBackgroundExecuted]() {
        bBackgroundExecuted.store(true);
    });

    FGameThreadTaskRunner::RunOnGameThread(Owner, [&bGameThreadExecuted]() {
        bGameThreadExecuted.store(true);
    });

    TestFalse(TEXT("宿主失效时后台任务直接短路不执行"), bBackgroundExecuted.load());
    TestFalse(TEXT("宿主失效时主线程续体直接短路不执行"), bGameThreadExecuted.load());

    FGameAsyncTaskHandle ValidOwnerHandle;
    UGameInstance* ActiveOwner = NewObject<UGameInstance>();
    std::atomic<int32> TaskStepCount{0};
    ValidOwnerHandle = FGameThreadTaskRunner::Run(ActiveOwner, [&TaskStepCount]() {
        TaskStepCount.fetch_add(1, std::memory_order_relaxed);
    });
    TestTrue(TEXT("有效宿主派发任务返回有效 FGameAsyncTaskHandle"), ValidOwnerHandle.IsValid());
    TestTrue(TEXT("FGameAsyncTaskHandle explicit operator bool 为 true"), static_cast<bool>(ValidOwnerHandle));
    TestFalse(TEXT("未取消任务 IsCancelled 为 false"), ValidOwnerHandle.IsCancelled());
    TestTrue(TEXT("WaitWithTimeout 等待任务完成返回 true"), ValidOwnerHandle.WaitWithTimeout(FTimespan::FromSeconds(2.0)));
    TestTrue(TEXT("Wait 完成后 IsCompleted 为 true"), ValidOwnerHandle.IsCompleted());
    TestEqual(TEXT("任务执行计数为 1"), TaskStepCount.load(std::memory_order_relaxed), 1);

    FGameAsyncTaskHandle StopHandle = FGameThreadTaskRunner::Run(ActiveOwner, []() {});
    TestTrue(TEXT("Stop 协同取消并等待完成返回 true"), StopHandle.Stop(FTimespan::FromSeconds(2.0)));
    ActiveOwner->MarkAsGarbage();

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTaskRunnerFlushTest, "Game.Core.Async.Tasks.TaskRunner.FlushInFlightTasks",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证事件驱动排空在飞任务、泵送主线程续体以及超时边界处理
 * @param Parameters 自动化框架参数（未使用）
 * @return 断言全部通过返回 true
 */
bool FGameTaskRunnerFlushTest::RunTest([[maybe_unused]] const FString& Parameters) {
    std::atomic<int32> CompletedCount{0};
    for (int32 Index = 0; Index < 5; ++Index) {
        FGameThreadTaskRunner::Run(
            FCancellationToken::None(),
            [&CompletedCount]() {
                FPlatformProcess::Yield();
                CompletedCount.fetch_add(1, std::memory_order_relaxed);
            }
        );
    }

    const bool bFlushed = FGameThreadTaskRunner::FlushInFlightTasks(5.0);
    TestTrue(TEXT("FlushInFlightTasks 超时前排空成功"), bFlushed);
    TestEqual(TEXT("全部 5 个任务均已完成"), CompletedCount.load(std::memory_order_relaxed), 5);
    TestEqual(TEXT("排空后在飞任务数为 0"), FGameThreadTaskRunner::GetInFlightTaskCount(), 0);

    FEventRef ContinuationDone(EEventMode::AutoReset);
    std::atomic<bool> bContinuationRan{false};
    FGameThreadTaskRunner::Run(
        FCancellationToken::None(),
        [&ContinuationDone, &bContinuationRan]() {
            FGameThreadTaskRunner::RunOnGameThread([&ContinuationDone, &bContinuationRan]() {
                bContinuationRan.store(IsInGameThread(), std::memory_order_release);
                ContinuationDone->Trigger();
            });
            ContinuationDone->Wait(2000);
        }
    );

    TestTrue(TEXT("含主线程续体等待的后台任务可被事件驱动排空且零死锁"), FGameThreadTaskRunner::FlushInFlightTasks(5.0));
    TestTrue(TEXT("排空过程中主线程续体被泵送执行"), bContinuationRan.load(std::memory_order_acquire));
    TestEqual(TEXT("续体任务排空后在飞计数归零"), FGameThreadTaskRunner::GetInFlightTaskCount(), 0);

    FEventRef StartedEvent(EEventMode::AutoReset);
    FEventRef ReleaseGate(EEventMode::ManualReset);
    FGameThreadTaskRunner::Run(
        FCancellationToken::None(),
        [&StartedEvent, &ReleaseGate]() {
            StartedEvent->Trigger();
            ReleaseGate->Wait(5000);
        }
    );

    TestTrue(TEXT("受门控的后台任务已启动"), StartedEvent->Wait(2000));
    TestFalse(TEXT("在飞任务阻塞时短超时 FlushInFlightTasks 应返回 false"), FGameThreadTaskRunner::FlushInFlightTasks(0.01));
    ReleaseGate->Trigger();
    TestTrue(TEXT("释放门控后 FlushInFlightTasks 排空返回 true"), FGameThreadTaskRunner::FlushInFlightTasks(5.0));
    TestEqual(TEXT("全部任务退出后在飞计数为 0"), FGameThreadTaskRunner::GetInFlightTaskCount(), 0);

    {
        FGameAsyncTaskHandle EmptyHandle;
        EmptyHandle.Cancel();
        TestTrue(TEXT("空句柄 WaitWithTimeout 立即返回 true"), EmptyHandle.WaitWithTimeout(FTimespan::FromSeconds(0.1)));
        TestFalse(TEXT("空句柄 Cancel 后 IsCancelled 为 false"), EmptyHandle.IsCancelled());

        FCancellationTokenSource PreCancelled;
        PreCancelled.Cancel();
        TestFalse(TEXT("预取消令牌 Run 返回空句柄"), FGameThreadTaskRunner::Run(PreCancelled.GetToken(), []() {}).IsValid());
        UGameInstance* TempOwner = NewObject<UGameInstance>(GetTransientPackage());
        TestFalse(TEXT("空任务回调 Run 返回空句柄"), FGameThreadTaskRunner::Run(TempOwner, nullptr).IsValid());
        FGameThreadTaskRunner::RunOnGameThread(nullptr);
        FGameThreadTaskRunner::RunOnGameThread(TempOwner, nullptr);

        std::atomic<bool> bWaitedWorkRan{false};
        FGameAsyncTaskHandle ValidWaitHandle = FGameThreadTaskRunner::Run(
            FCancellationToken::None(),
            [&bWaitedWorkRan]() {
                bWaitedWorkRan.store(true, std::memory_order_release);
            }
        );
        ValidWaitHandle.Wait();
        TestTrue(TEXT("ValidHandle.Wait 阻塞等待任务完成后标志已写入"), bWaitedWorkRan.load(std::memory_order_acquire));

        FEventRef GateStarted(EEventMode::AutoReset);
        FEventRef GateRelease(EEventMode::ManualReset);
        std::atomic<bool> bFlushedFromWorker{false};
        FGameThreadTaskRunner::Run(
            FCancellationToken::None(),
            [&GateStarted, &GateRelease]() {
                GateStarted->Trigger();
                GateRelease->Wait(5000);
            }
        );
        TestTrue(TEXT("待后台 Flush 任务已启动"), GateStarted->Wait(2000));
        TFuture<void> WorkerFlushFuture = Async(EAsyncExecution::Thread, [&bFlushedFromWorker]() {
            bFlushedFromWorker.store(FGameThreadTaskRunner::FlushInFlightTasks(5.0), std::memory_order_release);
        });
        GateRelease->Trigger();
        WorkerFlushFuture.Wait();
        TestTrue(TEXT("后台线程调用 FlushInFlightTasks 事件驱动排空成功"), bFlushedFromWorker.load(std::memory_order_acquire));

        std::atomic<bool> bClearedEpochSkipped{false};
        FEventRef EpochStarted(EEventMode::AutoReset);
        FEventRef EpochGate(EEventMode::ManualReset);
        FGameThreadTaskRunner::Run(
            FCancellationToken::None(),
            [&EpochStarted, &EpochGate, &bClearedEpochSkipped]() {
                EpochStarted->Trigger();
                EpochGate->Wait(5000);
                FGameThreadTaskRunner::RunOnGameThread([&bClearedEpochSkipped]() {
                    bClearedEpochSkipped.store(true, std::memory_order_release);
                });
            }
        );
        TestTrue(TEXT("旧纪元后台任务已启动"), EpochStarted->Wait(2000));
        FGameThreadTaskRunner::CancelAllPendingTasks();
        EpochGate->Trigger();
        TestTrue(TEXT("CancelAllPendingTasks 后旧纪元 任务排空成功"), FGameThreadTaskRunner::FlushInFlightTasks(5.0));
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        TestFalse(TEXT("CancelAllPendingTasks 旧纪元在飞任务派发的续体被纪元校验跳过"), bClearedEpochSkipped.load(std::memory_order_acquire));
    }

    {
        FCancellationTokenSource OwnerPreCts;
        OwnerPreCts.Cancel();
        UGameInstance* ValidOwner = NewObject<UGameInstance>();
        std::atomic<bool> bPreCancelledRan{false};
        FGameThreadTaskRunner::RunOnGameThread(ValidOwner, OwnerPreCts.GetToken(), [&bPreCancelledRan]() {
            bPreCancelledRan.store(true, std::memory_order_release);
        });
        FGameThreadTaskRunner::RunOnGameThread(OwnerPreCts.GetToken(), [&bPreCancelledRan]() {
            bPreCancelledRan.store(true, std::memory_order_release);
        });

        FCancellationTokenSource RuntimeCts;
        std::atomic<bool> bRuntimeOwnerTokenRan{false};
        std::atomic<bool> bRuntimeGlobalTokenRan{false};
        FGameThreadTaskRunner::RunOnGameThread(ValidOwner, RuntimeCts.GetToken(), [&bRuntimeOwnerTokenRan]() {
            bRuntimeOwnerTokenRan.store(true, std::memory_order_release);
        });
        FGameThreadTaskRunner::RunOnGameThread(RuntimeCts.GetToken(), [&bRuntimeGlobalTokenRan]() {
            bRuntimeGlobalTokenRan.store(true, std::memory_order_release);
        });
        RuntimeCts.Cancel();

        std::atomic<bool> bValidTokenRan{false};
        FCancellationTokenSource ActiveCts;
        FGameThreadTaskRunner::RunOnGameThread(ValidOwner, ActiveCts.GetToken(), [&bValidTokenRan]() {
            bValidTokenRan.store(true, std::memory_order_release);
        });

        UGameInstance* DeadOwner = NewObject<UGameInstance>();
        DeadOwner->MarkAsGarbage();
        TestFalse(TEXT("失效宿主 Run 提前拒绝返回无效句柄"), FGameThreadTaskRunner::Run(DeadOwner, []() {}).IsValid());
        TestFalse(TEXT("空闭包 Run 提前拒绝返回无效句柄"), FGameThreadTaskRunner::Run(FCancellationToken::None(), nullptr).IsValid());

        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        TestFalse(TEXT("预取消令牌投递的主线程续体绝不执行"), bPreCancelledRan.load(std::memory_order_acquire));
        TestFalse(TEXT("投递后执行前触发取消的宿主主线程续体自动跳过"), bRuntimeOwnerTokenRan.load(std::memory_order_acquire));
        TestFalse(TEXT("投递后执行前触发取消的全局主线程续体自动跳过"), bRuntimeGlobalTokenRan.load(std::memory_order_acquire));
        TestTrue(TEXT("有效宿主与未取消令牌组合正常完成主线程续体"), bValidTokenRan.load(std::memory_order_acquire));

        ValidOwner->MarkAsGarbage();
    }

    {
        FGameAsyncTaskHandle EmptyHandle;
        TestFalse(TEXT("空 FGameAsyncTaskHandle 调用 Cancel 返回 false"), EmptyHandle.Cancel());
        TestFalse(TEXT("空句柄 IsCancelled 返回 false"), EmptyHandle.IsCancelled());
        TestTrue(TEXT("空句柄 IsCompleted 返回 true"), EmptyHandle.IsCompleted());
        EmptyHandle.Wait();
        TestTrue(TEXT("空句柄 WaitWithTimeout 返回 true"), EmptyHandle.WaitWithTimeout(FTimespan::FromMilliseconds(1)));
        TestTrue(TEXT("空句柄 Stop 返回 true"), EmptyHandle.Stop(FTimespan::FromMilliseconds(1)));

        FEventRef HandleStarted(EEventMode::AutoReset);
        FEventRef HandleRelease(EEventMode::ManualReset);
        FGameAsyncTaskHandle GatedHandle = FGameThreadTaskRunner::Run(
            FCancellationToken::None(),
            [&HandleStarted, &HandleRelease]() {
                HandleStarted->Trigger();
                HandleRelease->Wait(3000);
            }
        );
        TestTrue(TEXT("带门闩后台任务已开始"), HandleStarted->Wait(2000));
        TestFalse(TEXT("门闩阻塞时 WaitWithTimeout(1ms) 精确返回 false 超时"), GatedHandle.WaitWithTimeout(FTimespan::FromMilliseconds(1)));
        TestTrue(TEXT("首次 Cancel 触发原子取消标志返回 true"), GatedHandle.Cancel());
        TestFalse(TEXT("重复 Cancel 幂等返回 false"), GatedHandle.Cancel());
        TestTrue(TEXT("Cancel 后 IsCancelled 为 true"), GatedHandle.IsCancelled());
        HandleRelease->Trigger();
        TestTrue(TEXT("释放门闩后 Stop 在超时内完成返回 true"), GatedHandle.Stop(FTimespan::FromSeconds(2)));
        GatedHandle.Wait();
        TestTrue(TEXT("Wait 后 IsCompleted 为 true"), GatedHandle.IsCompleted());

        FGameThreadTaskRunner::RunOnGameThread(nullptr);
        FGameThreadTaskRunner::Shutdown();

        std::atomic<bool> bPostShutdownRan{false};
        FGameAsyncTaskHandle PostShutdownHandle = FGameThreadTaskRunner::Run(
            FCancellationToken::None(),
            [&bPostShutdownRan]() {
                bPostShutdownRan.store(true, std::memory_order_release);
            }
        );
        PostShutdownHandle.Wait();
        TestTrue(TEXT("Shutdown 后依然支持正常派发新的后台任务并完成"), bPostShutdownRan.load(std::memory_order_acquire));

        UGameInstance* MidDeadOwner = NewObject<UGameInstance>();
        std::atomic<bool> bDeadOwnerGtRan{false};
        FGameThreadTaskRunner::RunOnGameThread(MidDeadOwner, FCancellationToken::None(), [&bDeadOwnerGtRan]() {
            bDeadOwnerGtRan.store(true, std::memory_order_release);
        });
        MidDeadOwner->MarkAsGarbage();
        FGameThreadTaskRunner::RunOnGameThread(FCancellationToken::None(), nullptr);
        FGameThreadTaskRunner::RunOnGameThread(MidDeadOwner, FCancellationToken::None(), nullptr);
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        TestFalse(TEXT("主线程续体投递后宿主失效则执行前被安全丢弃"), bDeadOwnerGtRan.load(std::memory_order_acquire));

        FEventRef TimeoutStarted(EEventMode::AutoReset);
        FEventRef TimeoutRelease(EEventMode::ManualReset);
        FGameAsyncTaskHandle BlockingHandle = FGameThreadTaskRunner::Run(
            FCancellationToken::None(),
            [&TimeoutStarted, &TimeoutRelease]() {
                TimeoutStarted->Trigger();
                TimeoutRelease->Wait(3000);
            }
        );
        TestTrue(TEXT("阻塞后台任务启动"), TimeoutStarted->Wait(2000));
        TestFalse(TEXT("在飞任务未完成时短超时 FlushInFlightTasks 返回 false"), FGameThreadTaskRunner::FlushInFlightTasks(0.005));
        TimeoutRelease->Trigger();
        TestTrue(TEXT("释放阻塞后 FlushInFlightTasks 顺利排空返回 true"), FGameThreadTaskRunner::FlushInFlightTasks(2.0));
        BlockingHandle.Wait();

        FEventRef BgFlushStarted(EEventMode::AutoReset);
        FEventRef BgFlushRelease(EEventMode::ManualReset);
        FGameAsyncTaskHandle BgFlushTarget = FGameThreadTaskRunner::Run(
            FCancellationToken::None(),
            [&BgFlushStarted, &BgFlushRelease]() {
                BgFlushStarted->Trigger();
                BgFlushRelease->Wait(3000);
            }
        );
        TestTrue(TEXT("后台排空验证任务已启动"), BgFlushStarted->Wait(2000));
        TFuture<bool> OffThreadTimeoutFlush = Async(EAsyncExecution::Thread, []() {
            return FGameThreadTaskRunner::FlushInFlightTasks(0.005);
        });
        TestFalse(TEXT("后台线程调用短超时 FlushInFlightTasks 精确超时返回 false"), OffThreadTimeoutFlush.Get());
        BgFlushRelease->Trigger();
        TFuture<bool> OffThreadSuccessFlush = Async(EAsyncExecution::Thread, []() {
            return FGameThreadTaskRunner::FlushInFlightTasks(2.0);
        });
        TestTrue(TEXT("后台线程释放阻塞后 FlushInFlightTasks 顺利排空返回 true"), OffThreadSuccessFlush.Get());
        BgFlushTarget.Wait();

        for (int32 BatchIdx = 0; BatchIdx < 16; ++BatchIdx) {
            (void)FGameThreadTaskRunner::Run(FCancellationToken::None(), []() {});
        }
        TestTrue(TEXT("批量短任务下立即 FlushInFlightTasks 顺利等待 Task 完成"), FGameThreadTaskRunner::FlushInFlightTasks(2.0));

        std::atomic<bool> bEpochCancelledGtRan{false};
        FGameThreadTaskRunner::RunOnGameThread([&bEpochCancelledGtRan]() {
            bEpochCancelledGtRan.store(true, std::memory_order_release);
        });
        FGameThreadTaskRunner::CancelAllPendingTasks();
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        TestFalse(TEXT("CancelAllPendingTasks 后旧世代未执行主线程续体被跳过"), bEpochCancelledGtRan.load(std::memory_order_acquire));
    }

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
