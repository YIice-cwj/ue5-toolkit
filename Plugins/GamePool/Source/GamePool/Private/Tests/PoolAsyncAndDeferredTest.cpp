/**
 * @file PoolAsyncAndDeferredTest.cpp
 * @brief 协程流式异步预热（含中途取消与软类引用）与多线程并发无锁延迟归还自动化测试
 */

#include <atomic>

#include "Subsystem/UObjectPoolSubsystem.h"

#include "Async/Async.h"
#include "Async/FCancellationTokenSource.h"
#include "Async/FGameThreadTaskRunner.h"
#include "Async/ParallelFor.h"
#include "Async/UThrottledTickerSubsystem.h"
#include "Async/UTimeSlicedTaskSubsystem.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Optional.h"
#include "Tests/AGamePoolableTestActor.h"
#include "Tests/UGamePoolableTestObject.h"

#if WITH_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "Tests/GamePoolTestUtils.h"

using Game::Pool::TestUtils::GetTestWorld;

namespace {

/**
 * @brief 软类异步预热延迟测试命令共享状态上下文
 */
struct FPoolSoftPrewarmLatentState {
    TWeakObjectPtr<UObjectPoolSubsystem> Pool;
    TWeakObjectPtr<UTimeSlicedTaskSubsystem> TaskSubsystem;
    TOptional<TGameCoroTask<int32>> ColdSoftActorTask;
    TOptional<TGameCoroTask<int32>> MissingSoftClassTask;
    int32 FramesWaited = 0;
};

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForPoolSoftPrewarmCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FPoolSoftPrewarmLatentState>,
    SharedState
);

/**
 * @brief 驱动时间切片子系统并等待冷/缺失软类流式预热协程收敛完成
 * @return 全部任务完成或超时返回 true
 */
bool FWaitForPoolSoftPrewarmCommand::Update() {
    if (SharedState->TaskSubsystem.IsValid()) {
        SharedState->TaskSubsystem->Tick(0.016f);
    }

    const bool bColdDone = SharedState->ColdSoftActorTask.IsSet() && SharedState->ColdSoftActorTask->IsDone();
    const bool bMissingDone = SharedState->MissingSoftClassTask.IsSet() && SharedState->MissingSoftClassTask->IsDone();
    if (bColdDone && bMissingDone) {
        if (TestRunner.TestTrue(TEXT("冷引擎蓝图软类流式预热完成"), SharedState->ColdSoftActorTask->GetResult().IsSuccess())) {
            TestRunner.TestEqual(TEXT("冷引擎蓝图软类成功生成 2 个实例"), SharedState->ColdSoftActorTask->GetResult().GetValue(), 2);
        }
        if (TestRunner.TestTrue(TEXT("缺失软类流式预热安全完成"), SharedState->MissingSoftClassTask->GetResult().IsSuccess())) {
            TestRunner.TestEqual(TEXT("缺失软类流式预热返回 0"), SharedState->MissingSoftClassTask->GetResult().GetValue(), 0);
        }
        if (SharedState->Pool.IsValid()) {
            SharedState->Pool->ClearAllPools();
        }
        return true;
    }

    if (++SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待软类流式预热协程完成超时"));
        if (SharedState->Pool.IsValid()) {
            SharedState->Pool->ClearAllPools();
        }
        return true;
    }
    return false;
}

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameObjectPoolPrewarmAsyncTest,
    "Game.Pool.PrewarmAsync",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 Actor C++20 协程分帧预热、容量上限截断、初始取消与中途取消熔断
 * @param Parameters 自动化测试参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameObjectPoolPrewarmAsyncTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UWorld* World = GetTestWorld();
    TestNotNull(TEXT("测试世界有效"), World);
    if (!World) {
        return false;
    }

    UObjectPoolSubsystem* Pool = World->GetSubsystem<UObjectPoolSubsystem>();
    UTimeSlicedTaskSubsystem* TaskSubsystem = World->GetSubsystem<UTimeSlicedTaskSubsystem>();
    TestNotNull(TEXT("对象池子系统有效"), Pool);
    TestNotNull(TEXT("时间切片子系统有效"), TaskSubsystem);
    if (!Pool || !TaskSubsystem) {
        return false;
    }

    const TSubclassOf<AActor> ActorClass = AGamePoolableTestActor::StaticClass();
    Pool->ClearPool(ActorClass);
    Pool->SetMaxPoolCapacity(ActorClass, 100);

    TaskSubsystem->SetFrameBudgetMilliseconds(50.0);
    TGameCoroTask<int32> InvalidAsyncPrewarm = Pool->PrewarmAsync(TSubclassOf<AActor>(nullptr), 5, 2);
    TestTrue(TEXT("空类协程预热立即完成"), InvalidAsyncPrewarm.IsDone());
    TestTrue(TEXT("空类协程结果状态正常"), InvalidAsyncPrewarm.GetResult().IsSuccess());
    TestEqual(TEXT("空类协程预热返回 0"), InvalidAsyncPrewarm.GetResult().GetValue(), 0);

    TGameCoroTask<int32> PrewarmTask = Pool->PrewarmAsync(ActorClass, 5, 2);
    int32 SafetyTicks = 0;
    while (!PrewarmTask.IsDone() && SafetyTicks < 20) {
        TaskSubsystem->Tick(0.016f);
        ++SafetyTicks;
    }
    TestTrue(TEXT("分帧渐进预热完成"), PrewarmTask.IsDone());
    TestTrue(TEXT("预热结果成功"), PrewarmTask.GetResult().IsSuccess());
    TestEqual(TEXT("生成数量正确"), PrewarmTask.GetResult().GetValue(), 5);
    TestEqual(TEXT("分帧预热完成全部 5 个空闲实例"), Pool->GetPoolStats(ActorClass).IdleCount, 5);

    Pool->SetMaxPoolCapacity(ActorClass, 7);
    TGameCoroTask<int32> CapTask = Pool->PrewarmAsync(ActorClass, 20, 2);
    SafetyTicks = 0;
    while (!CapTask.IsDone() && SafetyTicks < 20) {
        TaskSubsystem->Tick(0.016f);
        ++SafetyTicks;
    }
    TestTrue(TEXT("触达容量上限时协程正常完成"), CapTask.IsDone());
    TestEqual(TEXT("分帧预热触达最大空闲容量上限时自动短路停机"), Pool->GetPoolStats(ActorClass).IdleCount, 7);
    Pool->SetMaxPoolCapacity(ActorClass, 100);

    FCancellationTokenSource PreCanceledCts;
    PreCanceledCts.Cancel();
    TGameCoroTask<int32> CanceledTask = Pool->PrewarmAsync(ActorClass, 4, 2, PreCanceledCts.GetToken());
    TestTrue(TEXT("已取消令牌预热协程立即完成"), CanceledTask.IsDone());
    TestTrue(TEXT("已取消令牌任务状态为 Cancelled"), CanceledTask.IsCancelled());
    TestEqual(TEXT("取消分帧预热后不再新增实例"), Pool->GetPoolStats(ActorClass).IdleCount, 7);

    Pool->ClearPool(ActorClass);
    FCancellationTokenSource MidCts;
    TGameCoroTask<int32> MidCancelTask = Pool->PrewarmAsync(ActorClass, 10, 2, MidCts.GetToken());
    TestFalse(TEXT("首步让出后任务尚在运行中"), MidCancelTask.IsDone());
    TestEqual(TEXT("首步已生成 2 个实例"), Pool->GetPoolStats(ActorClass).IdleCount, 2);
    MidCts.Cancel();
    TaskSubsystem->Tick(0.016f);
    TestTrue(TEXT("中途取消后任务立即中止完成"), MidCancelTask.IsDone());
    TestTrue(TEXT("中途取消任务终态为 Cancelled"), MidCancelTask.IsCancelled());
    TestEqual(TEXT("中途取消后不再继续生成剩余实例"), Pool->GetPoolStats(ActorClass).IdleCount, 2);

    TaskSubsystem->SetFrameBudgetMilliseconds(FTimeSliceScheduler::DEFAULT_FRAME_BUDGET_MS);
    Pool->ClearPool(ActorClass);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameObjectPoolPrewarmPathAsyncTest,
    "Game.Pool.PrewarmPathAsync",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 Actor 与 UObject 基于软对象路径及 TSoftClassPtr 的流式协程预热与错配路径防护
 * @param Parameters 自动化测试参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameObjectPoolPrewarmPathAsyncTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UWorld* World = GetTestWorld();
    TestNotNull(TEXT("测试世界有效"), World);
    if (!World) {
        return false;
    }

    UObjectPoolSubsystem* Pool = World->GetSubsystem<UObjectPoolSubsystem>();
    UTimeSlicedTaskSubsystem* TaskSubsystem = World->GetSubsystem<UTimeSlicedTaskSubsystem>();
    TestNotNull(TEXT("对象池子系统有效"), Pool);
    TestNotNull(TEXT("时间切片子系统有效"), TaskSubsystem);
    if (!Pool || !TaskSubsystem) {
        return false;
    }

    const TSubclassOf<AActor> ActorClass = AGamePoolableTestActor::StaticClass();
    const TSubclassOf<UObject> ObjectClass = UGamePoolableTestObject::StaticClass();
    Pool->ClearAllPools();

    const FSoftObjectPath ValidActorPath(ActorClass);
    TGameCoroTask<int32> PrewarmTask = Pool->PrewarmAsync(ValidActorPath, 4, 1);
    int32 SafetyTicks = 0;
    while (!PrewarmTask.IsDone() && SafetyTicks < 20) {
        TaskSubsystem->Tick(0.016f);
        ++SafetyTicks;
    }
    TestTrue(TEXT("Actor 软路径流式预热协程执行完成"), PrewarmTask.IsDone());
    TestTrue(TEXT("Actor 软路径流式预热结果成功"), PrewarmTask.GetResult().IsSuccess());
    TestEqual(TEXT("Actor 软路径流式预热成功生成 4 个实例"), PrewarmTask.GetResult().GetValue(), 4);
    TestEqual(TEXT("Actor 池内实际空闲数为 4"), Pool->GetPoolStats(ActorClass).IdleCount, 4);

    const TSoftClassPtr<AActor> SoftActorClass(ActorClass);
    TGameCoroTask<int32> SoftActorTask = Pool->PrewarmAsync(SoftActorClass, 2, 2);
    SafetyTicks = 0;
    while (!SoftActorTask.IsDone() && SafetyTicks < 20) {
        TaskSubsystem->Tick(0.016f);
        ++SafetyTicks;
    }
    TestTrue(TEXT("TSoftClassPtr<AActor> 重载预热完成"), SoftActorTask.IsDone());
    TestEqual(TEXT("累计 Actor 空闲数为 6"), Pool->GetPoolStats(ActorClass).IdleCount, 6);

    const TSoftClassPtr<UObject> SoftObjectClass(ObjectClass);
    TGameCoroTask<int32> SoftObjTask = Pool->PrewarmObjectPoolAsync(SoftObjectClass, 5, 2);
    SafetyTicks = 0;
    while (!SoftObjTask.IsDone() && SafetyTicks < 20) {
        TaskSubsystem->Tick(0.016f);
        ++SafetyTicks;
    }
    TestTrue(TEXT("UObject 软类引用流式预热完成"), SoftObjTask.IsDone());
    TestTrue(TEXT("UObject 软类引用流式预热成功"), SoftObjTask.GetResult().IsSuccess());
    TestEqual(TEXT("UObject 软类引用成功生成 5 个实例"), SoftObjTask.GetResult().GetValue(), 5);
    TestEqual(TEXT("UObject 池内空闲数为 5"), Pool->GetObjectPoolStats(ObjectClass).IdleCount, 5);

    TGameCoroTask<int32> WrongClassPathTask = Pool->PrewarmObjectPoolAsync(ValidActorPath, 3, 2);
    TestTrue(TEXT("向 UObject 路径预热传入 AActor 路径安全返回 0"), WrongClassPathTask.IsDone() && WrongClassPathTask.GetResult().GetValue() == 0);

    FCancellationTokenSource Cts;
    Cts.Cancel();
    TGameCoroTask<int32> CanceledTask = Pool->PrewarmAsync(ValidActorPath, 5, 1, Cts.GetToken());
    TestTrue(TEXT("已取消令牌的预热协程立即完成"), CanceledTask.IsDone());
    TestTrue(TEXT("已取消令牌的预热协程返回失败状态"), CanceledTask.GetResult().IsFailure());

    FCancellationTokenSource MidStreamCts;
    TGameCoroTask<int32> MidStreamCancelTask = Pool->PrewarmAsync(
        FSoftObjectPath(TEXT("/Game/__UnitTest_CancelStreamClass.__UnitTest_CancelStreamClass_C")),
        2,
        1,
        MidStreamCts.GetToken()
    );
    TestFalse(TEXT("未加载软类流送预热进入挂起态"), MidStreamCancelTask.IsDone());
    MidStreamCts.Cancel();
    TestTrue(TEXT("挂起流送阶段取消令牌立即中止并清理句柄"), MidStreamCancelTask.IsCancelled());

    TSharedRef<FPoolSoftPrewarmLatentState> LatentState = MakeShared<FPoolSoftPrewarmLatentState>();
    LatentState->Pool = Pool;
    LatentState->TaskSubsystem = TaskSubsystem;
    LatentState->ColdSoftActorTask.Emplace(Pool->PrewarmAsync(
        FSoftObjectPath(TEXT("/Engine/Tutorial/BlueprintTutorials/TutorialAssets/Tutorial_BP_Class.Tutorial_BP_Class_C")),
        2,
        1
    ));
    LatentState->MissingSoftClassTask.Emplace(Pool->PrewarmAsync(
        FSoftObjectPath(TEXT("/Game/__UnitTest_PoolSoftMissing.__UnitTest_PoolSoftMissing_C")),
        2,
        1
    ));
    FCancellationTokenSource MidSoftCancelSrc;
    TGameCoroTask<int32> MidSoftCancelTask = Pool->PrewarmAsync(
        FSoftObjectPath(TEXT("/Game/__UnitTest_PoolSoftCancel.__UnitTest_PoolSoftCancel_C")),
        2,
        1,
        MidSoftCancelSrc.GetToken()
    );
    MidSoftCancelSrc.Cancel();
    TestTrue(TEXT("流式加载软类期间取消令牌立即中止预热协程"), MidSoftCancelTask.IsCancelled());

    ADD_LATENT_AUTOMATION_COMMAND(FWaitForPoolSoftPrewarmCommand(*this, LatentState));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameObjectPoolDeferredReleaseTest,
    "Game.Pool.DeferredRelease",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证多线程并发无锁延迟归还、精确成功计数、重复/非法项过滤与分批收割限流
 * @param Parameters 自动化测试参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameObjectPoolDeferredReleaseTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UWorld* World = GetTestWorld();
    TestNotNull(TEXT("测试世界有效"), World);
    if (!World) {
        return false;
    }

    UObjectPoolSubsystem* Pool = World->GetSubsystem<UObjectPoolSubsystem>();
    TestNotNull(TEXT("对象池子系统有效"), Pool);
    if (!Pool) {
        return false;
    }

    const TSubclassOf<AActor> ActorClass = AGamePoolableTestActor::StaticClass();
    const TSubclassOf<UObject> ObjClass = UGamePoolableTestObject::StaticClass();
    Pool->ClearAllPools();
    Pool->SetMaxPoolCapacity(ActorClass, 100);
    Pool->SetMaxObjectPoolCapacity(ObjClass, 100);

    AGamePoolableTestActor* Actor = Pool->AcquireActor<AGamePoolableTestActor>(ActorClass).GetValue();
    TestNotNull(TEXT("借出 Actor 有效"), Actor);
    if (!Actor) {
        return false;
    }

    const TGameStatusResult<void> RejectActorAsObj = Pool->ReleaseObjectDeferred(Actor);
    TestTrue(TEXT("ReleaseObjectDeferred 拒绝 AActor 实例"), RejectActorAsObj.IsFailure());
    TestEqual(TEXT("拒绝错误码为 InvalidClass"), RejectActorAsObj.GetError().ErrorCode, Game::PoolErrorCodes::InvalidClass);

    TestTrue(TEXT("首次无锁延迟入队 Actor 成功"), Pool->ReleaseActorDeferred(Actor).IsSuccess());
    TestTrue(TEXT("重复入队同一 Actor 入队本身成功"), Pool->ReleaseActorDeferred(Actor).IsSuccess());
    TestEqual(TEXT("收割前积压计数为 2"), Pool->GetPendingDeferredReleaseCount(), 2);

    const int32 HarvestedSingle = Pool->ProcessDeferredReleases(64);
    TestEqual(TEXT("重复入队仅成功归还 1 次，不虚报成功数"), HarvestedSingle, 1);
    TestEqual(TEXT("收割后积压清零"), Pool->GetPendingDeferredReleaseCount(), 0);
    TestEqual(TEXT("收割后活跃数归零"), Pool->GetPoolStats(ActorClass).ActiveCount, 0);
    TestEqual(TEXT("收割后空闲数为 1"), Pool->GetPoolStats(ActorClass).IdleCount, 1);
    TestTrue(TEXT("收割后 Actor 已被休眠隐藏"), Actor->IsHidden());

    AGamePoolableTestActor* ReacquireTarget = Pool->AcquireActor<AGamePoolableTestActor>(ActorClass).GetValue();
    TestEqual(TEXT("二次借出复用同一 Actor 实例"), ReacquireTarget, Actor);
    TestTrue(TEXT("陈旧条目防劫持：第 1 次延迟入队成功"), Pool->ReleaseActorDeferred(ReacquireTarget).IsSuccess());
    TestTrue(TEXT("陈旧条目防劫持：第 2 次重复延迟入队成功"), Pool->ReleaseActorDeferred(ReacquireTarget).IsSuccess());
    TestEqual(TEXT("仅收割第 1 条延迟条目归还实例"), Pool->ProcessDeferredReleases(1), 1);
    TestEqual(TEXT("第 2 条陈旧条目仍留在队列等待验证"), Pool->GetPendingDeferredReleaseCount(), 1);

    AGamePoolableTestActor* NewBorrower = Pool->AcquireActor<AGamePoolableTestActor>(ActorClass).GetValue();
    TestEqual(TEXT("新借用者重新复用该 Actor"), NewBorrower, Actor);
    TestFalse(TEXT("新借用者持有期间 Actor 处于可见激活态"), NewBorrower->IsHidden());
    TestEqual(TEXT("收割残留陈旧条目必须因世代不匹配被丢弃而非劫持活跃实例"), Pool->ProcessDeferredReleases(64), 0);
    TestFalse(TEXT("陈旧条目丢弃后新借用者 Actor 保持激活可见"), NewBorrower->IsHidden());
    TestEqual(TEXT("新借用者活跃计数仍为 1"), Pool->GetPoolStats(ActorClass).ActiveCount, 1);
    TestTrue(TEXT("新借用者正常归还"), Pool->ReleaseActor(NewBorrower).IsSuccess());

    constexpr int32 ConcurrentObjectCount = 32;
    TArray<UGamePoolableTestObject*> ConcurrentObjects;
    ConcurrentObjects.Reserve(ConcurrentObjectCount);
    for (int32 Index = 0; Index < ConcurrentObjectCount; ++Index) {
        UGamePoolableTestObject* Obj = Pool->AcquireObject<UGamePoolableTestObject>(ObjClass).GetValue();
        ConcurrentObjects.Add(Obj);
    }
    TestEqual(TEXT("并发测试前活跃 UObject 为 32"), Pool->GetObjectPoolStats(ObjClass).ActiveCount, ConcurrentObjectCount);

    std::atomic<int32> EnqueueSuccessCount{0};
    ParallelFor(ConcurrentObjectCount, [Pool, &ConcurrentObjects, &EnqueueSuccessCount](const int32 Index) {
        if (Pool->ReleaseObjectDeferred(ConcurrentObjects[Index]).IsSuccess()) {
            EnqueueSuccessCount.fetch_add(1, std::memory_order_relaxed);
        }
    });
    TestEqual(TEXT("多线程并发无锁入队 32 个 UObject 全部成功"), EnqueueSuccessCount.load(), ConcurrentObjectCount);

    TestEqual(TEXT("分批限流第 1 步最多收割 10 个"), Pool->ProcessDeferredReleases(10), 10);
    TestEqual(TEXT("分批限流第 2 步最多收割 10 个"), Pool->ProcessDeferredReleases(10), 10);
    TestEqual(TEXT("分批限流第 3 步收割剩余 12 个"), Pool->ProcessDeferredReleases(64), 12);
    TestEqual(TEXT("全部收割后 UObject 活跃数归零"), Pool->GetObjectPoolStats(ObjClass).ActiveCount, 0);
    TestEqual(TEXT("全部收割后 UObject 空闲数为 32"), Pool->GetObjectPoolStats(ObjClass).IdleCount, ConcurrentObjectCount);

    UGamePoolableTestObject* OverflowObj = Pool->AcquireObject<UGamePoolableTestObject>(ObjClass).GetValue();
    TestNotNull(TEXT("满队列溢出测试对象有效"), OverflowObj);
    int32 EnqueuedUntilFull = 0;
    TGameStatusResult<void> OverflowRes = TGameStatusResult<void>::Success();
    for (int32 Index = 0; Index < 1100; ++Index) {
        OverflowRes = Pool->ReleaseObjectDeferred(OverflowObj);
        if (OverflowRes.IsFailure()) {
            break;
        }
        ++EnqueuedUntilFull;
    }
    TestEqual(TEXT("无锁环形缓冲严格在 1024 容量处触发满队拒收"), EnqueuedUntilFull, 1024);
    TestTrue(TEXT("超出容量入队返回 Failure"), OverflowRes.IsFailure());
    TestEqual(TEXT("满队错误归属 ModuleId::Pool"), OverflowRes.GetError().ModuleId, Game::ModuleId::Pool);
    TestEqual(TEXT("满队错误码为 DeferredQueueFull"), OverflowRes.GetError().ErrorCode, Game::PoolErrorCodes::DeferredQueueFull);
    TestEqual(TEXT("清排满队列仅成功归还 1 次并清空 1024 条积压"), Pool->ProcessDeferredReleases(2048), 1);
    TestEqual(TEXT("清排后延迟队列积压归零"), Pool->GetPendingDeferredReleaseCount(), 0);

    AGamePoolableTestActor* OverflowActor = Pool->AcquireActor<AGamePoolableTestActor>(ActorClass).GetValue();
    if (TestNotNull(TEXT("Actor 满队测试借出成功"), OverflowActor)) {
        int32 ActorEnqueuedUntilFull = 0;
        TGameStatusResult<void> ActorOverflowRes = TGameStatusResult<void>::Success();
        for (int32 Index = 0; Index < 1100; ++Index) {
            ActorOverflowRes = Pool->ReleaseActorDeferred(OverflowActor);
            if (ActorOverflowRes.IsFailure()) {
                break;
            }
            ++ActorEnqueuedUntilFull;
        }
        TestEqual(TEXT("Actor 延迟队列同样严格在 1024 处触发满队拒收"), ActorEnqueuedUntilFull, 1024);
        TestTrue(TEXT("Actor 超出容量入队返回 DeferredQueueFull"), ActorOverflowRes.IsFailure());
        TestEqual(TEXT("Actor 清排满队列仅成功归还 1 次并清空积压"), Pool->ProcessDeferredReleases(2048), 1);
    }

    {
        UGameInstance* IsolatedGI = NewObject<UGameInstance>(GEngine);
        IsolatedGI->InitializeStandalone(FName(TEXT("PoolWorkerTeardownEvictionTestWorld")));
        UWorld* IsolatedWorld = IsolatedGI->GetWorld();
        UObjectPoolSubsystem* IsolatedPool = IsolatedWorld != nullptr ? IsolatedWorld->GetSubsystem<UObjectPoolSubsystem>() : nullptr;
        UThrottledTickerSubsystem* IsolatedTicker = IsolatedWorld != nullptr ? IsolatedWorld->GetSubsystem<UThrottledTickerSubsystem>() : nullptr;
        TestNotNull(TEXT("独立停机竞态测试子系统有效"), IsolatedPool);
        TestNotNull(TEXT("独立停机竞态测试节流器有效"), IsolatedTicker);

        if (IsolatedPool != nullptr && IsolatedTicker != nullptr) {
            FThrottledTickHandle DirectHandle = IsolatedTicker->RegisterIntervalTick(
                TWeakObjectPtr<UObject>(IsolatedPool),
                1.0f,
                [](float) {}
            );
            TestTrue(TEXT("节流句柄注销前处于活跃态"), DirectHandle.IsActive());
            TestTrue(TEXT("节流句柄主线程注销成功"), DirectHandle.Unregister());
            const bool bOffThreadActive = Async(EAsyncExecution::ThreadPool, [DirectHandle]() {
                return DirectHandle.IsActive();
            }).Get();
            TestFalse(TEXT("已注销的节流句柄在工作线程调用 IsActive 必须短路返回 false 且不触发线程断言"), bOffThreadActive);

            FPoolEvictionSettings EvictionCfg;
            EvictionCfg.bEnableEviction = true;
            EvictionCfg.CheckIntervalSeconds = 1.0f;
            EvictionCfg.IdleTimeToLiveSeconds = 60.0f;
            IsolatedPool->SetActorPoolEvictionSettings(ActorClass, EvictionCfg);

            IsolatedPool->Prewarm(ActorClass, 2);
            IsolatedPool->PrewarmObjectPool(UGamePoolableTestObject::StaticClass(), 2);
            UObject* TeardownObject =
                IsolatedPool->AcquireObject<UGamePoolableTestObject>(UGamePoolableTestObject::StaticClass()).GetValue();
            TestNotNull(TEXT("停机竞态测试借出 UObject 成功"), TeardownObject);

            AGamePoolableTestActor* TeardownActor = IsolatedPool->AcquireActor<AGamePoolableTestActor>(ActorClass).GetValue();
            TestNotNull(TEXT("停机竞态测试借出 Actor 成功"), TeardownActor);

            std::atomic<int32> CompletedIterations{0};
            std::atomic<bool> bStopWorker{false};
            TFuture<int32> WorkerFuture = Async(
                EAsyncExecution::ThreadPool,
                [IsolatedPool, TeardownActor, &CompletedIterations, &bStopWorker]() {
                    int32 Iterations = 0;
                    while (!bStopWorker.load(std::memory_order_acquire)) {
                        (void)IsolatedPool->ReleaseActorDeferred(TeardownActor);
                        (void)IsolatedPool->GetPendingDeferredReleaseCount();
                        ++Iterations;
                        CompletedIterations.store(Iterations, std::memory_order_release);
                    }
                    return Iterations;
                }
            );

            while (CompletedIterations.load(std::memory_order_acquire) < 1) {
                FPlatformProcess::YieldThread();
            }
            IsolatedPool->Deinitialize();
            bStopWorker.store(true, std::memory_order_release);
            const int32 WorkerIterations = WorkerFuture.Get();
            TestTrue(TEXT("工作线程在 Deinitialize 前真实完成至少 1 次并发投递与查询"), WorkerIterations > 0);
            TestEqual(TEXT("Deinitialize 后延迟释放队列待处理计数返回 0"), IsolatedPool->GetPendingDeferredReleaseCount(), 0);
            TestEqual(TEXT("Deinitialize 后 ProcessDeferredReleases 返回 0"), IsolatedPool->ProcessDeferredReleases(16), 0);
            TestEqual(TEXT("Deinitialize 后 FlushAllIdleInstances 返回 0"), IsolatedPool->FlushAllIdleInstances(true), 0);
            TestEqual(TEXT("Deinitialize 后 GetTelemetrySnapshot 总借出为 0"), IsolatedPool->GetTelemetrySnapshot().TotalAcquires, int64(0));
            TestTrue(TEXT("Deinitialize 后 AcquireActor 安全返回失败"), IsolatedPool->AcquireActor<AActor>(ActorClass).IsFailure());
            TestTrue(TEXT("Deinitialize 后 AcquireObject 安全返回失败"), IsolatedPool->AcquireObject<UGamePoolableTestObject>(UGamePoolableTestObject::StaticClass()).IsFailure());
            TestTrue(TEXT("Deinitialize 后 ReleaseActor 安全返回失败"), IsolatedPool->ReleaseActor(TeardownActor).IsFailure());
            TestTrue(TEXT("Deinitialize 后 ReleaseObject 安全返回失败"), IsolatedPool->ReleaseObject(TeardownObject).IsFailure());
            TestTrue(TEXT("Deinitialize 后 ReleaseObjectDeferred 安全返回失败"), IsolatedPool->ReleaseObjectDeferred(TeardownObject).IsFailure());
            IsolatedPool->SetActorPoolEvictionSettings(ActorClass, EvictionCfg);
            IsolatedPool->SetObjectPoolEvictionSettings(UGamePoolableTestObject::StaticClass(), EvictionCfg);
            TestEqual(TEXT("Deinitialize 后 ForceEvictExpired 返回 0"), IsolatedPool->ForceEvictExpired(4, 100.0), 0);
        }

        IsolatedGI->Shutdown();
    }

    TestTrue(TEXT("空 Actor 调用 ReleaseActorDeferred 返回 InvalidInstance"), Pool->ReleaseActorDeferred(nullptr).IsFailure());
    TestTrue(TEXT("空 Object 调用 ReleaseObjectDeferred 返回 InvalidInstance"), Pool->ReleaseObjectDeferred(nullptr).IsFailure());
    AGamePoolableTestActor* WrongKindActor = Pool->AcquireActor<AGamePoolableTestActor>(ActorClass).GetValue();
    TestTrue(TEXT("向 ReleaseObjectDeferred 传入 AActor 返回 InvalidClass"), Pool->ReleaseObjectDeferred(WrongKindActor).IsFailure());
    TestEqual(TEXT("ProcessDeferredReleases(0) 返回 0"), Pool->ProcessDeferredReleases(0), 0);
    TestTrue(TEXT("收割前通过常规途径归还 Actor 使延迟队列记录世代失效"), Pool->ReleaseActor(WrongKindActor).IsSuccess());
    if (AGamePoolableTestActor* ReusedForGen = Pool->AcquireActor<AGamePoolableTestActor>(ActorClass).GetValue()) {
        TestTrue(TEXT("压入新世代 Actor 至延迟队列"), Pool->ReleaseActorDeferred(ReusedForGen).IsSuccess());
        ReusedForGen->Destroy();
        TestEqual(TEXT("已被销毁的对象在收割阶段被自动跳过"), Pool->ProcessDeferredReleases(16), 0);
    }

    Pool->Prewarm(ActorClass, 2);
    TestEqual(TEXT("预热 2 个空闲 Actor"), Pool->GetPoolStats(ActorClass).IdleCount, 2);
    TFuture<void> OffThreadTrimFuture = Async(EAsyncExecution::ThreadPool, []() {
        FCoreDelegates::GetMemoryTrimDelegate().Broadcast();
    });
    OffThreadTrimFuture.Wait();
    FGameThreadTaskRunner::FlushInFlightTasks();
    TestEqual(TEXT("工作线程触发内存修剪后在 GameThread 自动清退空闲 Actor"), Pool->GetPoolStats(ActorClass).IdleCount, 0);

    TGameCoroTask<int32> ZeroPrewarmTask = Pool->PrewarmAsync(ActorClass, 0, 2);
    TestTrue(TEXT("PrewarmCount <= 0 时协程预热立即返回 0"), ZeroPrewarmTask.IsDone() && ZeroPrewarmTask.GetResult().GetValue() == 0);
    TGameCoroTask<int32> InvalidPathPrewarmTask = Pool->PrewarmAsync(FSoftObjectPath(), 3, 2);
    TestTrue(TEXT("空软路径协程预热立即返回 0"), InvalidPathPrewarmTask.IsDone() && InvalidPathPrewarmTask.GetResult().GetValue() == 0);

    Pool->ClearAllPools();
    return true;
}

#endif  // WITH_AUTOMATION_TESTS
