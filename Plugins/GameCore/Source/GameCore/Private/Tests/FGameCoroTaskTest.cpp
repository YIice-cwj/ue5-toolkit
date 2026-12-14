/**
 * @file FGameCoroTaskTest.cpp
 * @brief C++20 协程原语集 (TGameCoroTask & FGameCoroAwaiters) 自动化单元测试
 */

#include "Async/FGameCoroAwaiters.h"
#include "Async/FCancellationTokenSource.h"
#include "Async/FTimeSliceScheduler.h"
#include "Async/TGameCoroTask.h"
#include "Async/UThrottledTickerSubsystem.h"
#include "Async/UTimeSlicedTaskSubsystem.h"

#if WITH_AUTOMATION_TESTS

#include "Async/Async.h"
#include "Async/TaskGraphInterfaces.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/Event.h"
#include "HAL/PlatformProcess.h"
#include "Misc/AutomationTest.h"

#include <atomic>

namespace {

/**
 * @brief 追踪协程帧内局部变量构造与析构次数的 RAII 守卫
 */
struct FCoroFrameRaiiTracker {
    int32* DestructCounter = nullptr;

    explicit FCoroFrameRaiiTracker(int32* InCounter) noexcept
        : DestructCounter(InCounter) {
    }

    ~FCoroFrameRaiiTracker() {
        if (DestructCounter != nullptr) {
            ++(*DestructCounter);
        }
    }

    FCoroFrameRaiiTracker(const FCoroFrameRaiiTracker&) = delete;
    FCoroFrameRaiiTracker& operator=(const FCoroFrameRaiiTracker&) = delete;
};

/**
 * @brief 同步计算的叶子子协程
 * @param BaseValue 输入基数
 * @return 翻倍结果协程
 */
TGameCoroTask<int32> ComputeLeafCoro(int32 BaseValue) {
    co_return BaseValue * 2;
}

/**
 * @brief 嵌套等待子协程的父协程
 * @param Scheduler 节流调度器引用
 * @param InputValue 输入数值
 * @return 累加计算结果协程
 */
TGameCoroTask<int32> ComputeParentCoro(FThrottledTickScheduler& Scheduler, int32 InputValue) {
    const TGameResult<int32> ChildRes = co_await ComputeLeafCoro(InputValue);
    if (ChildRes.IsFailure()) {
        co_return -1;
    }
    co_await Game::Coro::WaitSeconds(Scheduler, 0.1f);
    co_return ChildRes.GetValue() + 10;
}

/**
 * @brief 验证无返回值 void 协程
 * @param Scheduler 节流调度器引用
 * @param OutVisitedStep 输出步进计数
 * @return void 协程任务
 */
TGameCoroTask<void> RunVoidCoro(FThrottledTickScheduler& Scheduler, int32& OutVisitedStep) {
    OutVisitedStep = 1;
    co_await Game::Coro::WaitSeconds(Scheduler, 0.05f);
    OutVisitedStep = 2;
    co_return;
}

/**
 * @brief 绑定 UObject 宿主并在挂起期间测试宿主销毁自毁的协程
 * @param Owner 宿主对象指针
 * @param Scheduler 节流调度器引用
 * @param OutRaiiDestructCount 协程帧局部 RAII 对象析构计数器
 * @param OutPostAwaitExecutedCount 挂起点之后的业务代码执行计数器
 * @return 整型结果协程
 */
TGameCoroTask<int32> RunOwnerGuardedCoro(
    UObject* Owner,
    FThrottledTickScheduler& Scheduler,
    int32& OutRaiiDestructCount,
    int32& OutPostAwaitExecutedCount
) {
    FCoroFrameRaiiTracker LocalRaii(&OutRaiiDestructCount);
    co_await Game::Coro::BindContext(Owner);
    co_await Game::Coro::WaitSeconds(Scheduler, 0.2f);
    ++OutPostAwaitExecutedCount;
    co_return 999;
}

/**
 * @brief 绑定外部协同取消令牌的测试协程
 * @param Token 协同取消令牌
 * @param Scheduler 节流调度器引用
 * @param OutRaiiDestructCount 协程帧局部 RAII 析构计数
 * @param OutPostAwaitExecutedCount 挂起点后业务代码执行计数
 * @return 整型结果协程
 */
TGameCoroTask<int32> RunTokenGuardedCoro(
    FCancellationToken Token,
    FThrottledTickScheduler& Scheduler,
    int32& OutRaiiDestructCount,
    int32& OutPostAwaitExecutedCount
) {
    FCoroFrameRaiiTracker LocalRaii(&OutRaiiDestructCount);
    co_await Game::Coro::BindCancellationToken(MoveTemp(Token));
    co_await Game::Coro::WaitSeconds(Scheduler, 0.2f);
    ++OutPostAwaitExecutedCount;
    co_return 777;
}

/**
 * @brief 验证跨线程切换与后台计算自动回主线程的协程
 * @param bOutRanInBackground 输出是否在后台线程运行过
 * @param bOutResumedOnGameThread 输出是否恢复在 GameThread
 * @return 组合计算结果协程
 */
TGameCoroTask<int32> RunCrossThreadCoro(
    std::atomic<bool>& bOutRanInBackground,
    std::atomic<bool>& bOutResumedOnGameThread
) {
    co_await Game::Coro::SwitchToBackground();
    bOutRanInBackground.store(!IsInGameThread(), std::memory_order_release);

    co_await Game::Coro::SwitchToGameThread();
    bOutResumedOnGameThread.store(IsInGameThread(), std::memory_order_release);

    const int32 BgResult = co_await Game::Coro::RunOnBackground<int32>([]() {
        return 64;
    });
    co_return BgResult + (IsInGameThread() ? 36 : 0);
}

/**
 * @brief 验证条件等待与帧预算时间切片让出的协程
 * @param TickScheduler 节流调度器
 * @param SliceScheduler 时间切片调度器
 * @param bConditionFlag 外部条件引用
 * @param OutSliceProgress 输出切片推进进度
 * @return 完成后的累计值协程
 */
TGameCoroTask<int32> RunWaitUntilAndSliceCoro(
    FThrottledTickScheduler& TickScheduler,
    FTimeSliceScheduler& SliceScheduler,
    bool& bConditionFlag,
    int32& OutSliceProgress
) {
    co_await Game::Coro::WaitUntil(TickScheduler, 0.05f, [&bConditionFlag]() {
        return bConditionFlag;
    });

    for (int32 Step = 0; Step < 3; ++Step) {
        ++OutSliceProgress;
        co_await Game::Coro::YieldTimeSlice(SliceScheduler);
    }

    co_return OutSliceProgress * 10;
}

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroBasicAndNestedTest,
    "Game.Core.Async.Coro.BasicAndNested",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证协程基础返回值、void 特化、嵌套子协程 co_await 与完成回调
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroBasicAndNestedTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler Scheduler;

    TGameCoroTask<int32> ParentTask = ComputeParentCoro(Scheduler, 21);
    TestEqual(TEXT("挂起等待期间状态为 Running"), ParentTask.GetStatus(), EGameCoroStatus::Running);
    TestFalse(TEXT("未完成前 GetResult 返回 InvalidState 失败"), ParentTask.GetResult().IsSuccess());

    int32 CallbackResult = 0;
    ParentTask.WhenCompleted([&CallbackResult](TGameResult<int32> Result) {
        if (Result.IsSuccess()) {
            CallbackResult = Result.GetValue();
        }
    });

    Scheduler.Tick(0.05f);
    TestFalse(TEXT("0.05s 时尚未到达 0.1s 延时"), ParentTask.IsDone());

    Scheduler.Tick(0.06f);
    TestTrue(TEXT("累计 0.11s 后父协程执行完成"), ParentTask.IsCompleted());
    TestEqual(TEXT("嵌套子协程返回值 (21*2)+10 = 52"), ParentTask.GetResult().GetValueOr(-1), 52);
    TestEqual(TEXT("WhenCompleted 回调准确收到结果 52"), CallbackResult, 52);

    int32 VoidStep = 0;
    TGameCoroTask<void> VoidTask = RunVoidCoro(Scheduler, VoidStep);
    TestEqual(TEXT("void 协程 Eager 执行首段至首个挂起点"), VoidStep, 1);
    Scheduler.Tick(0.06f);
    TestTrue(TEXT("void 协程恢复并完成"), VoidTask.IsCompleted());
    TestEqual(TEXT("void 协程完成第二段逻辑"), VoidStep, 2);
    TestTrue(TEXT("void 协程 GetResult 为 Success"), VoidTask.GetResult().IsSuccess());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroOwnerDestructionAbortTest,
    "Game.Core.Async.Coro.OwnerDestructionAbortAndRaii",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证挂起期间宿主 UObject 被销毁时挂起点直接拦截并销毁协程帧（零悬垂恢复、局部 RAII 正常析构）
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroOwnerDestructionAbortTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler Scheduler;
    UGameInstance* TempOwner = NewObject<UGameInstance>();
    TestNotNull(TEXT("成功创建临时宿主 UObject"), TempOwner);

    int32 RaiiDestructCount = 0;
    int32 PostAwaitExecutedCount = 0;

    TGameCoroTask<int32> Task = RunOwnerGuardedCoro(
        TempOwner,
        Scheduler,
        RaiiDestructCount,
        PostAwaitExecutedCount
    );

    TestEqual(TEXT("挂起期间局部 RAII 对象尚未析构"), RaiiDestructCount, 0);
    TestFalse(TEXT("协程处于挂起态"), Task.IsDone());

    TempOwner->MarkAsGarbage();
    Scheduler.Tick(0.25f);

    TestTrue(TEXT("宿主销毁后协程状态自动转为 Cancelled"), Task.IsCancelled());
    TestEqual(TEXT("挂起点之后的悬垂业务代码执行次数严格为 0"), PostAwaitExecutedCount, 0);
    TestEqual(TEXT("协程帧被安全 destroy，局部 RAII 对象精确析构 1 次"), RaiiDestructCount, 1);
    TestTrue(TEXT("GetResult 返回 Cancelled 错误码"), Task.GetResult().IsFailure());
    TestEqual(
        TEXT("错误码为 Game::CommonErrorCodes::Cancelled"),
        Task.GetResult().GetError().ErrorCode,
        Game::CommonErrorCodes::Cancelled
    );

    int32 NullOwnerRaiiCount = 0;
    int32 NullOwnerPostCount = 0;
    TGameCoroTask<int32> NullOwnerTask = RunOwnerGuardedCoro(
        nullptr,
        Scheduler,
        NullOwnerRaiiCount,
        NullOwnerPostCount
    );
    TestTrue(TEXT("传入 nullptr 宿主在 BindContext 处立即拦截并置为 Cancelled"), NullOwnerTask.IsCancelled());
    TestEqual(TEXT("nullptr 宿主后续代码 0 次执行"), NullOwnerPostCount, 0);
    TestEqual(TEXT("nullptr 宿主协程帧立即自毁并析构局部 RAII"), NullOwnerRaiiCount, 1);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroCancellationAndSchedulerClearTest,
    "Game.Core.Async.Coro.CancellationAndSchedulerClear",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FCancellationToken 取消、Task.Cancel() 以及调度器 ClearAll 清空时的协程帧零泄漏自毁
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroCancellationAndSchedulerClearTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler Scheduler;
    FCancellationTokenSource Cts;

    int32 TokenRaiiDestructs = 0;
    int32 TokenPostExecs = 0;
    TGameCoroTask<int32> TokenTask = RunTokenGuardedCoro(
        Cts.GetToken(),
        Scheduler,
        TokenRaiiDestructs,
        TokenPostExecs
    );

    Cts.Cancel();
    Scheduler.Tick(0.05f);

    TestTrue(TEXT("取消令牌触发后协程转为 Cancelled"), TokenTask.IsCancelled());
    TestEqual(TEXT("取消后挂起点后代码 0 次执行"), TokenPostExecs, 0);
    TestEqual(TEXT("取消后协程帧安全销毁并触发 RAII 析构"), TokenRaiiDestructs, 1);

    int32 ClearRaiiDestructs = 0;
    int32 ClearPostExecs = 0;
    TGameCoroTask<int32> ClearTask = RunTokenGuardedCoro(
        FCancellationToken::None(),
        Scheduler,
        ClearRaiiDestructs,
        ClearPostExecs
    );
    TestFalse(TEXT("ClearAll 前协程正在挂起"), ClearTask.IsDone());

    Scheduler.ClearAll();
    TestTrue(TEXT("调度器 ClearAll 销毁回调闭包时 FGameCoroSuspensionGuard 自动标记 Cancelled"), ClearTask.IsCancelled());
    TestEqual(TEXT("调度器清空后协程帧自动 destroy 零内存泄漏"), ClearRaiiDestructs, 1);
    TestEqual(TEXT("挂起点后代码 0 次执行"), ClearPostExecs, 0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroCrossThreadAndSliceTest,
    "Game.Core.Async.Coro.CrossThreadAndTimeSlice",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证协程主线程/后台工作线程往返切换、WaitUntil 条件轮询与 YieldTimeSlice 分帧切片推进
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroCrossThreadAndSliceTest::RunTest([[maybe_unused]] const FString& Parameters) {
    std::atomic<bool> bRanInBackground{false};
    std::atomic<bool> bResumedOnGameThread{false};

    TGameCoroTask<int32> ThreadTask = RunCrossThreadCoro(bRanInBackground, bResumedOnGameThread);

    const double TimeoutDeadline = FPlatformTime::Seconds() + 2.0;
    while (!ThreadTask.IsDone() && FPlatformTime::Seconds() < TimeoutDeadline) {
        FPlatformProcess::Yield();
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
    }

    TestTrue(TEXT("跨线程协程顺利执行完成"), ThreadTask.IsCompleted());
    TestTrue(TEXT("SwitchToBackground 确实在后台工作线程恢复"), bRanInBackground.load(std::memory_order_acquire));
    TestTrue(TEXT("SwitchToGameThread 确实切回 GameThread 主线程"), bResumedOnGameThread.load(std::memory_order_acquire));
    TestEqual(TEXT("RunOnBackground 返回值并回主线程汇总为 100"), ThreadTask.GetResult().GetValueOr(0), 100);

    FThrottledTickScheduler TickScheduler;
    FTimeSliceScheduler SliceScheduler;
    double VirtualClock = 0.0;
    SliceScheduler.SetClockSource([&VirtualClock]() {
        VirtualClock += 0.002;
        return VirtualClock;
    });
    SliceScheduler.SetFrameBudgetMilliseconds(1.0);

    bool bReadyFlag = false;
    int32 SliceProgress = 0;
    TGameCoroTask<int32> SliceTask = RunWaitUntilAndSliceCoro(
        TickScheduler,
        SliceScheduler,
        bReadyFlag,
        SliceProgress
    );

    TickScheduler.Tick(0.06f);
    TestEqual(TEXT("条件未满足前 SliceProgress 为 0"), SliceProgress, 0);

    bReadyFlag = true;
    TickScheduler.Tick(0.06f);
    TestEqual(TEXT("条件满足后唤醒并执行第 1 步后挂起在 YieldTimeSlice"), SliceProgress, 1);

    SliceScheduler.Step();
    TestEqual(TEXT("第 1 次帧切片 Step 推进至 2"), SliceProgress, 2);

    SliceScheduler.Step();
    TestEqual(TEXT("第 2 次帧切片 Step 推进至 3"), SliceProgress, 3);

    SliceScheduler.Step();
    TestTrue(TEXT("第 3 次帧切片 Step 后协程全部完成"), SliceTask.IsCompleted());
    TestEqual(TEXT("切片协程最终返回值为 30"), SliceTask.GetResult().GetValueOr(0), 30);

    return true;
}

namespace {

TGameCoroTask<int32> RunNextFrameTestCoro(FThrottledTickScheduler& Scheduler, int32& OutStep) {
    OutStep = 1;
    co_await Game::Coro::NextFrame(Scheduler);
    OutStep = 2;
    co_await Game::Coro::NextFrame(Scheduler);
    OutStep = 3;
    co_return 42;
}

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroNextFrameTest,
    "Game.Core.Async.Coro.NextFrame",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 C++20 协程通过 NextFrame 跨帧挂起与下一次心跳精确恢复
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroNextFrameTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler TickScheduler;
    int32 StepValue = 0;

    TGameCoroTask<int32> CoroTask = RunNextFrameTestCoro(TickScheduler, StepValue);
    TestEqual(TEXT("初始执行至首个 NextFrame 挂起点，Step 为 1"), StepValue, 1);
    TestFalse(TEXT("协程尚未完成"), CoroTask.IsCompleted());

    TickScheduler.Tick(0.016f);
    TestEqual(TEXT("单帧 Tick 后推进至第 2 步并再次挂起"), StepValue, 2);
    TestFalse(TEXT("协程尚未完成"), CoroTask.IsCompleted());

    TickScheduler.Tick(0.016f);
    TestEqual(TEXT("第二次 Tick 后推进至第 3 步"), StepValue, 3);
    TestTrue(TEXT("两次 NextFrame 后协程全部完成"), CoroTask.IsCompleted());
    TestEqual(TEXT("协程最终返回值一致"), CoroTask.GetResult().GetValueOr(0), 42);

    return true;
}

namespace {

TGameCoroTask<int32> RunLongSuspendCoro(
    FThrottledTickScheduler& Scheduler,
    int32& OutRaiiDestructCount,
    int32& OutPostAwaitExecutedCount
) {
    FCoroFrameRaiiTracker LocalRaii(&OutRaiiDestructCount);
    co_await Game::Coro::WaitSeconds(Scheduler, 100.0f);
    ++OutPostAwaitExecutedCount;
    co_return 100;
}

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroImmediateCancelTest,
    "Game.Core.Async.Coro.ImmediateCancelAndCallback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 Task.Cancel() 立即唤醒挂起守卫自毁协程帧并立即派发 WhenCompleted
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroImmediateCancelTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler Scheduler;
    int32 RaiiDestructCount = 0;
    int32 PostAwaitExecutedCount = 0;

    TGameCoroTask<int32> Task = RunLongSuspendCoro(
        Scheduler,
        RaiiDestructCount,
        PostAwaitExecutedCount
    );

    TestFalse(TEXT("协程正在挂起 100s"), Task.IsDone());
    TestEqual(TEXT("RAII 尚未析构"), RaiiDestructCount, 0);

    bool bCallbackInvoked = false;
    Task.WhenCompleted([&bCallbackInvoked](TGameResult<int32> Result) {
        if (Result.IsFailure() && Result.GetError().ErrorCode == Game::CommonErrorCodes::Cancelled) {
            bCallbackInvoked = true;
        }
    });

    const bool bCancelled = Task.Cancel();
    TestTrue(TEXT("Cancel() 首次返回 true"), bCancelled);
    TestTrue(TEXT("Cancel() 后协程立即转为 Cancelled"), Task.IsCancelled());
    TestTrue(TEXT("WhenCompleted 回调立即被触发"), bCallbackInvoked);
    TestEqual(TEXT("挂起中的协程帧立即被自毁，RAII 析构 1 次"), RaiiDestructCount, 1);
    TestEqual(TEXT("挂起点后代码 0 次执行"), PostAwaitExecutedCount, 0);

    Scheduler.Tick(200.0f);
    TestEqual(TEXT("后续 Tick 绝不会重复执行业务"), PostAwaitExecutedCount, 0);
    TestEqual(TEXT("RAII 对象绝不重复析构"), RaiiDestructCount, 1);

    return true;
}

namespace {

/**
 * @brief 同步挂起失败触发立即中止的 WaitSeconds 测试协程
 * @param OutRaiiDestructCount RAII 局部析构计数
 * @param OutPostExecCount 挂起点后执行计数
 * @return 整型结果协程
 */
TGameCoroTask<int32> RunNullSchedulerWaitCoro(int32& OutRaiiDestructCount, int32& OutPostExecCount) {
    FCoroFrameRaiiTracker LocalRaii(&OutRaiiDestructCount);
    co_await Game::Coro::WaitSeconds(static_cast<const UObject*>(nullptr), 1.0f);
    ++OutPostExecCount;
    co_return 1;
}

/**
 * @brief 同步空闭包触发立即中止的 RunOnBackground 测试协程
 * @param OutRaiiDestructCount RAII 局部析构计数
 * @param OutPostExecCount 挂起点后执行计数
 * @return 整型结果协程
 */
TGameCoroTask<int32> RunEmptyBackgroundWorkCoro(int32& OutRaiiDestructCount, int32& OutPostExecCount) {
    FCoroFrameRaiiTracker LocalRaii(&OutRaiiDestructCount);
    const int32 Val = co_await Game::Coro::RunOnBackground<int32>(TFunction<int32()>{});
    ++OutPostExecCount;
    co_return Val;
}

/**
 * @brief 跨线程高频挂起与并发取消压力测试协程
 * @param AtomicDestructCounter 原子析构计数
 * @return 整型结果协程
 */
TGameCoroTask<int32> RunConcurrentCancelStressCoro(std::atomic<int32>& AtomicDestructCounter) {
    struct FAtomicRaiiTracker {
        std::atomic<int32>* Counter = nullptr;
        ~FAtomicRaiiTracker() {
            if (Counter != nullptr) {
                Counter->fetch_add(1, std::memory_order_acq_rel);
            }
        }
    };
    FAtomicRaiiTracker Tracker{&AtomicDestructCounter};
    co_await Game::Coro::SwitchToBackground();
    co_await Game::Coro::SwitchToGameThread();
    co_return 7;
}

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroSuspendAbortAndConcurrentCancelTest,
    "Game.Core.Async.Coro.SuspendAbortAndConcurrentCancel",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 SuspendWithGuard 同步中止与多线程并发 Cancel/Resume 下的零 UAF 与零丢失唤醒
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroSuspendAbortAndConcurrentCancelTest::RunTest([[maybe_unused]] const FString& Parameters) {
    int32 NullSchedRaii = 0;
    int32 NullSchedPost = 0;
    TGameCoroTask<int32> NullSchedTask = RunNullSchedulerWaitCoro(NullSchedRaii, NullSchedPost);
    TestTrue(TEXT("空调度器 WaitSeconds 同步中止转为 Cancelled"), NullSchedTask.IsCancelled());
    TestEqual(TEXT("空调度器同步中止精准析构局部 RAII 1 次"), NullSchedRaii, 1);
    TestEqual(TEXT("空调度器同步中止后继代码 0 次执行"), NullSchedPost, 0);

    int32 EmptyWorkRaii = 0;
    int32 EmptyWorkPost = 0;
    TGameCoroTask<int32> EmptyWorkTask = RunEmptyBackgroundWorkCoro(EmptyWorkRaii, EmptyWorkPost);
    TestTrue(TEXT("空闭包 RunOnBackground 同步中止转为 Cancelled"), EmptyWorkTask.IsCancelled());
    TestEqual(TEXT("空闭包同步中止精准析构局部 RAII 1 次"), EmptyWorkRaii, 1);
    TestEqual(TEXT("空闭包同步中止后继代码 0 次执行"), EmptyWorkPost, 0);

    constexpr int32 Iterations = 64;
    std::atomic<int32> DestroyedFrames{0};
    TArray<TGameCoroTask<int32>> Tasks;
    Tasks.Reserve(Iterations);

    for (int32 Index = 0; Index < Iterations; ++Index) {
        TGameCoroTask<int32> Task = RunConcurrentCancelStressCoro(DestroyedFrames);
        if ((Index & 1) == 0) {
            Task.Cancel();
        }
        Tasks.Add(MoveTemp(Task));
    }

    const double Deadline = FPlatformTime::Seconds() + 5.0;
    while (FPlatformTime::Seconds() < Deadline) {
        bool bAllDone = true;
        for (const TGameCoroTask<int32>& Task : Tasks) {
            if (!Task.IsDone()) {
                bAllDone = false;
                break;
            }
        }
        if (bAllDone && DestroyedFrames.load(std::memory_order_acquire) == Iterations) {
            break;
        }
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        FPlatformProcess::Yield();
    }

    int32 CompletedOrCancelledCount = 0;
    for (const TGameCoroTask<int32>& Task : Tasks) {
        if (Task.IsDone()) {
            ++CompletedOrCancelledCount;
        }
    }
    TestEqual(TEXT("全部并发挂起/取消协程均收敛至终态（零丢失唤醒）"), CompletedOrCancelledCount, Iterations);
    TestEqual(TEXT("全部协程帧均精准销毁 1 次（零泄漏/零重删）"), DestroyedFrames.load(std::memory_order_acquire), Iterations);

    return true;
}

namespace {

/**
 * @brief 高频往返校验 SwitchToBackground / SwitchToGameThread 严格线程亲和性的测试协程
 * @param BgViolations 后台亲和性违例计数器
 * @param GtViolations 主线程亲和性违例计数器
 * @return 成功返回 1
 */
TGameCoroTask<int32> RunThreadAffinityVerifyCoro(
    std::atomic<int32>& BgViolations,
    std::atomic<int32>& GtViolations
) {
    co_await Game::Coro::SwitchToBackground();
    if (IsInGameThread()) {
        BgViolations.fetch_add(1, std::memory_order_relaxed);
    }

    co_await Game::Coro::SwitchToGameThread();
    if (!IsInGameThread()) {
        GtViolations.fetch_add(1, std::memory_order_relaxed);
    }

    const int32 Val = co_await Game::Coro::RunOnBackground<int32>([&BgViolations]() {
        if (IsInGameThread()) {
            BgViolations.fetch_add(1, std::memory_order_relaxed);
        }
        return 1;
    });
    if (!IsInGameThread()) {
        GtViolations.fetch_add(1, std::memory_order_relaxed);
    }
    co_return Val;
}

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroThreadAffinityStressTest,
    "Game.Core.Async.Coro.CrossThreadAffinityStress",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 高频压力验证跨线程协程切换 100% 落在目标线程恢复（绝不被 await_suspend 调用线程劫持）
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroThreadAffinityStressTest::RunTest([[maybe_unused]] const FString& Parameters) {
    constexpr int32 Iterations = 64;
    std::atomic<int32> BgViolations{0};
    std::atomic<int32> GtViolations{0};

    TArray<TGameCoroTask<int32>> Tasks;
    Tasks.Reserve(Iterations);
    for (int32 Index = 0; Index < Iterations; ++Index) {
        Tasks.Add(RunThreadAffinityVerifyCoro(BgViolations, GtViolations));
    }

    const double Deadline = FPlatformTime::Seconds() + 5.0;
    while (FPlatformTime::Seconds() < Deadline) {
        bool bAllCompleted = true;
        for (const TGameCoroTask<int32>& Task : Tasks) {
            if (!Task.IsCompleted()) {
                bAllCompleted = false;
                break;
            }
        }
        if (bAllCompleted) {
            break;
        }
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        FPlatformProcess::Yield();
    }

    int32 Sum = 0;
    for (const TGameCoroTask<int32>& Task : Tasks) {
        if (Task.IsCompleted()) {
            Sum += Task.GetResult().GetValueOr(0);
        }
    }
    TestEqual(TEXT("全部 64 条跨线程亲和性测试协程均成功完成"), Sum, Iterations);
    TestEqual(TEXT("SwitchToBackground/RunOnBackground 0 次误落主线程"), BgViolations.load(std::memory_order_acquire), 0);
    TestEqual(TEXT("SwitchToGameThread 0 次误落工作线程"), GtViolations.load(std::memory_order_acquire), 0);

    return true;
}

namespace {

TGameCoroTask<int32> RunSameThreadSwitchAndZeroWaitCoro(FThrottledTickScheduler& Scheduler, int32& OutSteps) {
    OutSteps = 1;
    co_await Game::Coro::SwitchToGameThread();
    OutSteps = 2;
    co_await Game::Coro::WaitSeconds(Scheduler, 0.0f);
    OutSteps = 3;
    co_return 77;
}

TGameCoroTask<int32> RunEmptyPredicateWaitUntilCoro(FThrottledTickScheduler& Scheduler, int32& OutPostExec) {
    co_await Game::Coro::WaitUntil(Scheduler, 0.05f, TFunction<bool()>{});
    ++OutPostExec;
    co_return 1;
}

TGameCoroTask<int32> RunNullSliceYieldCoro(int32& OutPostExec) {
    co_await Game::Coro::YieldTimeSlice(static_cast<const UObject*>(nullptr));
    ++OutPostExec;
    co_return 1;
}

TGameCoroTask<int32> RunNullNextFrameCoro(int32& OutPostExec) {
    co_await Game::Coro::NextFrame(static_cast<const UObject*>(nullptr));
    ++OutPostExec;
    co_return 1;
}

TGameCoroTask<int32> RunWorldOverloadAwaitersCoro(UWorld* World, bool& bCondition, int32& OutProgress) {
    co_await Game::Coro::WaitUntil(World, 0.01f, [&bCondition]() {
        return bCondition;
    });
    OutProgress = 1;
    co_await Game::Coro::NextFrame(World);
    OutProgress = 2;
    co_return 88;
}

TGameCoroTask<void> RunVoidLongSuspendCoro(FThrottledTickScheduler& Scheduler, int32& OutPostExec) {
    co_await Game::Coro::WaitSeconds(Scheduler, 50.0f);
    ++OutPostExec;
    co_return;
}

TGameCoroTask<int32> RunOffGameThreadOwnerAbortCoro(
    UObject* Owner,
    FEventRef& EnteredBgEvent,
    FEventRef& OwnerMarkedEvent,
    int32& OutPostExec
) {
    co_await Game::Coro::BindContext(Owner);
    co_await Game::Coro::SwitchToBackground();
    EnteredBgEvent->Trigger();
    OwnerMarkedEvent->Wait(2000);
    co_await Game::Coro::SwitchToGameThread();
    ++OutPostExec;
    co_return 9;
}

TGameCoroTask<int32> RunCancelRightBeforeReturnCoro(FCancellationTokenSource& Cts, FCancellationToken Token) {
    co_await Game::Coro::BindCancellationToken(MoveTemp(Token));
    Cts.Cancel();
    co_return 42;
}

TGameCoroTask<void> RunCancelRightBeforeVoidReturnCoro(FCancellationTokenSource& Cts, FCancellationToken Token) {
    co_await Game::Coro::BindCancellationToken(MoveTemp(Token));
    Cts.Cancel();
    co_return;
}

TGameCoroTask<int32> RunPreCancelledWaitSecondsCoro(FThrottledTickScheduler& Scheduler, FCancellationToken Token, int32& OutPostExec) {
    co_await Game::Coro::BindCancellationToken(MoveTemp(Token));
    co_await Game::Coro::WaitSeconds(Scheduler, 1.0f);
    ++OutPostExec;
    co_return 5;
}

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroBoundaryAwaitersAndReturnTest,
    "Game.Core.Async.Coro.BoundaryAwaitersAndReturnGuards",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证协程边界情况（同线程切主线直通、零秒等待、空参数中止、World 重载、终态后补回调与 return 前取消兜底）
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameCoroBoundaryAwaitersAndReturnTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler Scheduler;
    int32 ImmediateSteps = 0;
    TGameCoroTask<int32> ImmediateTask = RunSameThreadSwitchAndZeroWaitCoro(Scheduler, ImmediateSteps);
    TestTrue(TEXT("主线程 SwitchToGameThread 与零秒 WaitSeconds 同步直通完成"), ImmediateTask.IsCompleted());
    TestEqual(TEXT("全部步进直通至 3"), ImmediateSteps, 3);
    TestEqual(TEXT("直通返回值精确为 77"), ImmediateTask.GetResult().GetValueOr(0), 77);

    ImmediateTask.WhenCompleted(nullptr);
    int32 LateCompletedVal = -1;
    ImmediateTask.WhenCompleted([&LateCompletedVal](TGameResult<int32> Res) {
        if (Res.IsSuccess()) {
            LateCompletedVal = Res.GetValue();
        }
    });
    TestEqual(TEXT("已完成任务后补 WhenCompleted 立即同步执行回调"), LateCompletedVal, 77);

    int32 NullPredicatePost = 0;
    TestTrue(TEXT("空条件 WaitUntil 同步中止转为 Cancelled"), RunEmptyPredicateWaitUntilCoro(Scheduler, NullPredicatePost).IsCancelled());
    TestEqual(TEXT("空条件 WaitUntil 后继代码未执行"), NullPredicatePost, 0);

    int32 NullSlicePost = 0;
    TestTrue(TEXT("空调度器 YieldTimeSlice 同步中止转为 Cancelled"), RunNullSliceYieldCoro(NullSlicePost).IsCancelled());
    TestEqual(TEXT("空调度器 YieldTimeSlice 后继代码未执行"), NullSlicePost, 0);

    int32 NullNextPost = 0;
    TestTrue(TEXT("空调度器 NextFrame 同步中止转为 Cancelled"), RunNullNextFrameCoro(NullNextPost).IsCancelled());
    TestEqual(TEXT("空调度器 NextFrame 后继代码未执行"), NullNextPost, 0);

    int32 VoidPost = 0;
    TGameCoroTask<void> VoidSuspendTask = RunVoidLongSuspendCoro(Scheduler, VoidPost);
    TestEqual(TEXT("挂起中 void 任务 GetResult 返回 InvalidState"), VoidSuspendTask.GetResult().GetError().ErrorCode, Game::CommonErrorCodes::InvalidState);
    TestTrue(TEXT("取消挂起 void 任务返回 true"), VoidSuspendTask.Cancel());
    TestEqual(TEXT("取消后 void 任务 GetResult 返回 Cancelled"), VoidSuspendTask.GetResult().GetError().ErrorCode, Game::CommonErrorCodes::Cancelled);
    TestEqual(TEXT("取消后 void 任务后继未执行"), VoidPost, 0);

    {
        FCancellationTokenSource PreCts;
        PreCts.Cancel();
        int32 PreCancelPost = 0;
        TGameCoroTask<int32> PreCancelledWait = RunPreCancelledWaitSecondsCoro(Scheduler, PreCts.GetToken(), PreCancelPost);
        TestTrue(TEXT("预取消令牌触发 BindContext 自毁为 Cancelled"), PreCancelledWait.IsCancelled());
        TestEqual(TEXT("预取消令牌后继代码未执行"), PreCancelPost, 0);
    }

    {
        FCancellationTokenSource ReturnCts;
        TGameCoroTask<int32> LateCancelValueTask = RunCancelRightBeforeReturnCoro(ReturnCts, ReturnCts.GetToken());
        TestTrue(TEXT("co_return 前令牌取消触发 return_value 兜底转为 Cancelled"), LateCancelValueTask.IsCancelled());

        FCancellationTokenSource VoidReturnCts;
        TGameCoroTask<void> LateCancelVoidTask = RunCancelRightBeforeVoidReturnCoro(VoidReturnCts, VoidReturnCts.GetToken());
        TestTrue(TEXT("void co_return 前令牌取消触发 return_void 兜底转为 Cancelled"), LateCancelVoidTask.IsCancelled());
    }

    {
        UGameInstance* OffThreadOwner = NewObject<UGameInstance>(GetTransientPackage());
        FEventRef EnteredBgEvent(EEventMode::AutoReset);
        FEventRef OwnerMarkedEvent(EEventMode::ManualReset);
        int32 OffThreadPost = 0;
        TGameCoroTask<int32> OffThreadTask = RunOffGameThreadOwnerAbortCoro(
            OffThreadOwner,
            EnteredBgEvent,
            OwnerMarkedEvent,
            OffThreadPost
        );
        TestTrue(TEXT("协程已切换至后台工作线程"), EnteredBgEvent->Wait(2000));
        OffThreadOwner->MarkAsGarbage();
        OwnerMarkedEvent->Trigger();
        const double Deadline = FPlatformTime::Seconds() + 2.0;
        while (!OffThreadTask.IsDone() && FPlatformTime::Seconds() < Deadline) {
            FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            FPlatformProcess::Yield();
        }
        TestTrue(TEXT("后台期间宿主在主线程被 MarkAsGarbage 后在主线程安全自毁转为 Cancelled"), OffThreadTask.IsCancelled());
        TestEqual(TEXT("后台宿主失效后切回主线程代码未执行"), OffThreadPost, 0);
    }

    if (GEngine != nullptr) {
        UGameInstance* StandaloneGI = NewObject<UGameInstance>(GEngine);
        StandaloneGI->InitializeStandalone(FName(TEXT("CoroAwaiterWorldOverloadTest")));
        if (UWorld* TestWorld = StandaloneGI->GetWorld()) {
            bool bWorldCond = false;
            int32 WorldProgress = 0;
            TGameCoroTask<int32> WorldTask = RunWorldOverloadAwaitersCoro(TestWorld, bWorldCond, WorldProgress);
            if (UThrottledTickerSubsystem* TickerSub = UThrottledTickerSubsystem::GetPtr(TestWorld)) {
                bWorldCond = true;
                TickerSub->Tick(0.02f);
                TestEqual(TEXT("World 重载 WaitUntil 恢复推进至 1"), WorldProgress, 1);
                TickerSub->Tick(0.02f);
                TestEqual(TEXT("World 重载 NextFrame 恢复推进至 2"), WorldProgress, 2);
                TestTrue(TEXT("World 重载协程执行完成"), WorldTask.IsCompleted());
                TestEqual(TEXT("World 重载协程返回值精确为 88"), WorldTask.GetResult().GetValueOr(0), 88);
            }
        }
        StandaloneGI->Shutdown();
    }

    return true;
}

namespace {

TGameCoroTask<TUniquePtr<int32>> RunMoveOnlyUniquePtrCoro(int32 Payload) {
    co_await Game::Coro::SwitchToGameThread();
    co_return MakeUnique<int32>(Payload);
}

TGameCoroTask<TUniquePtr<int32>> RunMoveOnlySuspendedCoro(FThrottledTickScheduler& Scheduler, int32 Payload) {
    co_await Game::Coro::WaitSeconds(Scheduler, 50.0f);
    co_return MakeUnique<int32>(Payload);
}

TGameCoroTask<int32> RunBackgroundVoidAwaitCoro(std::atomic<bool>& bExecutedOnBg) {
    co_await Game::Coro::RunOnBackground<void>([&bExecutedOnBg]() {
        bExecutedOnBg.store(!IsInGameThread(), std::memory_order_release);
    });
    co_return bExecutedOnBg.load(std::memory_order_acquire) ? 101 : 0;
}

TGameCoroTask<int32> RunPushCancelCoro(
    FThrottledTickScheduler& Scheduler,
    FCancellationToken Token,
    int32& OutPostExec
) {
    co_await Game::Coro::BindCancellationToken(Token);
    co_await Game::Coro::WaitSeconds(Scheduler, 60.0f);
    ++OutPostExec;
    co_return 55;
}

TGameCoroTask<int32> RunImmediateCompletedCoro(int32 Value) {
    co_return Value;
}

} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoroTaskRegressionAndVoidTest,
    "Game.Core.Async.CoroTask.MoveOnlyAndPushCancel",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证仅移动协程 TakeResult、WhenCompleted、无返回值后台 awaiter 与外部取消令牌推送中止
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameCoroTaskRegressionAndVoidTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FThrottledTickScheduler Scheduler;

    {
        TGameCoroTask<TUniquePtr<int32>> MoveTask = RunMoveOnlyUniquePtrCoro(2026);
        TestTrue(TEXT("仅移动协程已完成"), MoveTask.IsCompleted());
        TGameResult<TUniquePtr<int32>> Extracted = MoveTask.TakeResult();
        TestTrue(TEXT("TakeResult 返回成功状态"), Extracted.IsSuccess());
        TestTrue(TEXT("TakeResult 移动提取出有效 TUniquePtr"), Extracted.GetValue().IsValid());
        if (Extracted.GetValue().IsValid()) {
            TestEqual(TEXT("TUniquePtr 解引用值精确为 2026"), *Extracted.GetValue(), 2026);
        }

        TGameCoroTask<TUniquePtr<int32>> PendingMoveTask = RunMoveOnlySuspendedCoro(Scheduler, 99);
        TGameResult<TUniquePtr<int32>> PendingRes = PendingMoveTask.TakeResult();
        TestEqual(TEXT("挂起中仅移动任务 TakeResult 返回 InvalidState"), PendingRes.GetError().ErrorCode, Game::CommonErrorCodes::InvalidState);
        TestTrue(TEXT("取消挂起仅移动任务返回 true"), PendingMoveTask.Cancel());
        TestEqual(TEXT("已取消仅移动任务 TakeResult 返回 Cancelled"), PendingMoveTask.TakeResult().GetError().ErrorCode, Game::CommonErrorCodes::Cancelled);

        TGameCoroTask<TUniquePtr<int32>> CallbackMoveTask = RunMoveOnlyUniquePtrCoro(777);
        int32 MovedCallbackVal = 0;
        CallbackMoveTask.WhenCompleted([&MovedCallbackVal](TGameResult<TUniquePtr<int32>> Res) {
            if (Res.IsSuccess() && Res.GetValue().IsValid()) {
                MovedCallbackVal = *Res.GetValue();
            }
        });
        TestEqual(TEXT("仅移动类型 WhenCompleted 正确交付 TUniquePtr"), MovedCallbackVal, 777);
    }

    {
        std::atomic<bool> bExecutedOnBg{false};
        TGameCoroTask<int32> BgVoidTask = RunBackgroundVoidAwaitCoro(bExecutedOnBg);
        const double Deadline = FPlatformTime::Seconds() + 3.0;
        while (!BgVoidTask.IsDone() && FPlatformTime::Seconds() < Deadline) {
            FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            FPlatformProcess::Yield();
        }
        TestTrue(TEXT("RunOnBackground<void> 协程按期完成"), BgVoidTask.IsCompleted());
        TestEqual(TEXT("RunOnBackground<void> 确实在后台线程执行并切回 GameThread"), BgVoidTask.GetResult().GetValueOr(0), 101);
    }

    {
        FCancellationTokenSource Cts;
        int32 PushPostExec = 0;
        TGameCoroTask<int32> PushTask = RunPushCancelCoro(Scheduler, Cts.GetToken(), PushPostExec);
        TestFalse(TEXT("推送取消前协程仍处于运行态"), PushTask.IsDone());
        Cts.Cancel();
        TestTrue(TEXT("外部取消令牌触发后无需等待 Tick 即进入 Cancelled"), PushTask.IsCancelled());
        TestEqual(TEXT("推送取消后协程后续代码未执行"), PushPostExec, 0);
    }

    {
        TGameCoroTask<int32> DoneTask = RunImmediateCompletedCoro(42);
        TestTrue(TEXT("立即完成协程处于 Completed"), DoneTask.IsCompleted());
        TestFalse(TEXT("对已完成协程调用 Cancel 应返回 false"), DoneTask.Cancel());
        TestTrue(TEXT("Cancel 失败后协程保持 Completed 状态"), DoneTask.IsCompleted());
        TestEqual(TEXT("已完成协程结果不受冗余 Cancel 影响"), DoneTask.GetResult().GetValueOr(0), 42);
    }

    {
        FTimeSliceScheduler TimeSliceScheduler;
        bool bPolledReady = false;
        auto WaitUntilCoro = [](FThrottledTickScheduler& InSched, bool& bReadyFlag) -> TGameCoroTask<int32> {
            co_await Game::Coro::NextFrame(InSched);
            co_await Game::Coro::WaitUntil(InSched, 0.01f, [&bReadyFlag]() { return bReadyFlag; });
            co_return 55;
        };
        TGameCoroTask<int32> PollTask = WaitUntilCoro(Scheduler, bPolledReady);
        Scheduler.Tick(0.02f);
        Scheduler.Tick(0.02f);
        TestFalse(TEXT("条件未满足前 WaitUntil 保持挂起"), PollTask.IsDone());
        bPolledReady = true;
        Scheduler.Tick(0.02f);
        TestTrue(TEXT("条件满足后 WaitUntil 恢复并完成"), PollTask.IsCompleted());
        TestEqual(TEXT("WaitUntil 完成后返回 55"), PollTask.GetResult().GetValueOr(0), 55);

        auto TimeSliceCoro = [](FTimeSliceScheduler& InSlice) -> TGameCoroTask<int32> {
            co_await Game::Coro::YieldTimeSlice(InSlice);
            co_return 88;
        };
        TGameCoroTask<int32> SliceTask = TimeSliceCoro(TimeSliceScheduler);
        TestFalse(TEXT("YieldTimeSlice 入队前未完成"), SliceTask.IsDone());
        TimeSliceScheduler.Step(0.01);
        TestTrue(TEXT("YieldTimeSlice 步进后恢复并完成"), SliceTask.IsCompleted());
        TestEqual(TEXT("YieldTimeSlice 返回 88"), SliceTask.GetResult().GetValueOr(0), 88);

        UObject* NonWorldCtx = GetTransientPackage();
        TestTrue(TEXT("无世界 Context 下 WaitSeconds(UObject) 中止转为 Cancelled"), [&]() {
            auto T = [](const UObject* Ctx) -> TGameCoroTask<int32> {
                co_await Game::Coro::WaitSeconds(Ctx, 0.1f);
                co_return 1;
            }(NonWorldCtx);
            return T.IsCancelled();
        }());
        TestTrue(TEXT("无世界 Context 下 WaitUntil(UObject) 中止转为 Cancelled"), [&]() {
            auto T = [](const UObject* Ctx) -> TGameCoroTask<int32> {
                co_await Game::Coro::WaitUntil(Ctx, 0.1f, []() { return false; });
                co_return 1;
            }(NonWorldCtx);
            return T.IsCancelled();
        }());
        TestTrue(TEXT("无世界 Context 下 NextFrame(UObject) 中止转为 Cancelled"), [&]() {
            auto T = [](const UObject* Ctx) -> TGameCoroTask<int32> {
                co_await Game::Coro::NextFrame(Ctx);
                co_return 1;
            }(NonWorldCtx);
            return T.IsCancelled();
        }());
        TestTrue(TEXT("无世界 Context 下 YieldTimeSlice(UObject) 中止转为 Cancelled"), [&]() {
            auto T = [](const UObject* Ctx) -> TGameCoroTask<int32> {
                co_await Game::Coro::YieldTimeSlice(Ctx);
                co_return 1;
            }(NonWorldCtx);
            return T.IsCancelled();
        }());
    }

    {
        UGameInstance* BgOwner = NewObject<UGameInstance>();
        std::atomic<bool> bBgFrameDestroyed{false};
        struct FBgFrameProbe {
            std::atomic<bool>* Flag = nullptr;
            ~FBgFrameProbe() {
                if (Flag != nullptr) {
                    Flag->store(true, std::memory_order_release);
                }
            }
        };
        auto OffThreadCancelCoro = [&Scheduler](UGameInstance* InOwner, std::atomic<bool>& Flag) -> TGameCoroTask<int32> {
            FBgFrameProbe Probe{&Flag};
            co_await Game::Coro::BindContext(InOwner);
            co_await Game::Coro::WaitSeconds(Scheduler, 5.0f);
            co_return 9;
        };
        TGameCoroTask<int32> OffThreadTask = OffThreadCancelCoro(BgOwner, bBgFrameDestroyed);
        TFuture<bool> CancelFuture = Async(EAsyncExecution::ThreadPool, [&OffThreadTask]() {
            return OffThreadTask.Cancel();
        });
        TestTrue(TEXT("工作线程并发 Cancel 绑定主线程销毁宿主的协程返回 true"), CancelFuture.Get());
        const double BgDeadline = FPlatformTime::Seconds() + 3.0;
        while ((!OffThreadTask.IsDone() || !bBgFrameDestroyed.load(std::memory_order_acquire))
            && FPlatformTime::Seconds() < BgDeadline) {
            FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            FPlatformProcess::Yield();
        }
        TestTrue(TEXT("工作线程取消并派发回 GameThread 安全销毁协程帧"), bBgFrameDestroyed.load(std::memory_order_acquire));
        BgOwner->MarkAsGarbage();
    }

    {
        auto ZeroWaitAndSwitchCoro = [&Scheduler]() -> TGameCoroTask<int32> {
            co_await Game::Coro::SwitchToBackground();
            co_await Game::Coro::WaitSeconds(Scheduler, 0.0f);
            co_await Game::Coro::SwitchToGameThread();
            co_return 77;
        };
        TGameCoroTask<int32> ZeroWaitTask = ZeroWaitAndSwitchCoro();
        const double ZeroWaitDeadline = FPlatformTime::Seconds() + 3.0;
        while (!ZeroWaitTask.IsDone() && FPlatformTime::Seconds() < ZeroWaitDeadline) {
            FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            FPlatformProcess::Yield();
        }
        TestTrue(TEXT("后台 WaitSeconds(0) + SwitchToGameThread 协程顺利完成"), ZeroWaitTask.IsCompleted());
        TestEqual(TEXT("返回结果精确为 77"), ZeroWaitTask.GetResult().GetValueOr(0), 77);

        auto PreCancelMidAwaitCoro = [&Scheduler](FCancellationToken InToken) -> TGameCoroTask<void> {
            co_await Game::Coro::BindCancellationToken(InToken);
            co_await Game::Coro::WaitSeconds(Scheduler, 1.0f);
            co_return;
        };
        FCancellationTokenSource DoubleCancelCts;
        TGameCoroTask<void> PreCancelVoidTask = PreCancelMidAwaitCoro(DoubleCancelCts.GetToken());
        TestTrue(TEXT("首次 Cancel 成功"), PreCancelVoidTask.Cancel());
        TestFalse(TEXT("重复 Cancel 安全返回 false"), PreCancelVoidTask.Cancel());
        TestTrue(TEXT("void 协程取消后处于 Cancelled"), PreCancelVoidTask.IsCancelled());

        int32 PostDoneCallbackVal = 0;
        ZeroWaitTask.WhenCompleted([&PostDoneCallbackVal](TGameResult<int32> Res) {
            PostDoneCallbackVal = Res.GetValueOr(0);
        });
        TestEqual(TEXT("对已完成协程注册 WhenCompleted 立即触发回调"), PostDoneCallbackVal, 77);

        if (GEngine != nullptr) {
            UGameInstance* WorldGI = NewObject<UGameInstance>(GEngine);
            WorldGI->InitializeStandalone(FName(TEXT("CoroAwaitersWorldTest")));
            if (UWorld* TestWorld = WorldGI->GetWorld()) {
                bool bWorldUntilReady = true;
                auto WorldWaitCoro = [TestWorld, &bWorldUntilReady]() -> TGameCoroTask<int32> {
                    co_await Game::Coro::WaitSeconds(TestWorld, 0.0f);
                    co_await Game::Coro::WaitUntil(TestWorld, 0.0f, [&bWorldUntilReady]() { return bWorldUntilReady; });
                    co_await Game::Coro::NextFrame(TestWorld);
                    co_await Game::Coro::YieldTimeSlice(TestWorld);
                    co_return 99;
                };
                TGameCoroTask<int32> WorldTask = WorldWaitCoro();
                UThrottledTickerSubsystem::Get(TestWorld).Tick(0.016f);
                UTimeSlicedTaskSubsystem::Get(TestWorld).Tick(0.016f);
                TestTrue(TEXT("真实 UWorld 下的 WaitSeconds/WaitUntil/NextFrame/YieldTimeSlice 全部完成"), WorldTask.IsCompleted());
                TestEqual(TEXT("世界上下文协程返回值精确为 99"), WorldTask.GetResult().GetValueOr(0), 99);
            }
            WorldGI->Shutdown();
        }
    }

    {
        auto CopyableValueCoro = [&Scheduler]() -> TGameCoroTask<int32> {
            co_await Game::Coro::WaitSeconds(Scheduler, 0.0f);
            co_return 512;
        };
        TGameCoroTask<int32> ConsumedTask = CopyableValueCoro();
        TestTrue(TEXT("协程完成返回 Result"), ConsumedTask.IsCompleted());
        const TGameResult<int32> FirstTake = ConsumedTask.TakeResult();
        TestTrue(TEXT("B-05 首次 TakeResult 成功"), FirstTake.IsSuccess());
        TestEqual(TEXT("首次 TakeResult 值精确为 512"), FirstTake.GetValue(), 512);
        const TGameResult<int32> SecondTake = ConsumedTask.TakeResult();
        TestTrue(TEXT("B-05 二次 TakeResult 失败"), SecondTake.IsFailure());
        TestEqual(TEXT("B-05 二次 TakeResult 返回 InvalidState 而非 NotCompleted"), SecondTake.GetError().ErrorCode, Game::CommonErrorCodes::InvalidState);
        const TGameResult<int32> PostTakeGet = ConsumedTask.GetResult();
        TestTrue(TEXT("B-05 TakeResult 后再 GetResult 返回消费失败"), PostTakeGet.IsFailure());
        TestEqual(TEXT("B-05 TakeResult 后再 GetResult 返回 InvalidState"), PostTakeGet.GetError().ErrorCode, Game::CommonErrorCodes::InvalidState);

        auto MoveOnlyCoro = [&Scheduler]() -> TGameCoroTask<TUniquePtr<int32>> {
            co_await Game::Coro::WaitSeconds(Scheduler, 0.0f);
            co_return MakeUnique<int32>(777);
        };
        TGameCoroTask<TUniquePtr<int32>> MoveOnlyTask = MoveOnlyCoro();
        TGameResult<TUniquePtr<int32>> MoveFirst = MoveOnlyTask.TakeResult();
        TestTrue(TEXT("仅移动 TUniquePtr 首次 TakeResult 成功"), MoveFirst.IsSuccess());
        TestEqual(TEXT("仅移动值精确为 777"), *MoveFirst.GetValue(), 777);
        TGameResult<TUniquePtr<int32>> MoveSecond = MoveOnlyTask.TakeResult();
        TestTrue(TEXT("仅移动值二次 TakeResult 安全返回失败"), MoveSecond.IsFailure());
        TestEqual(TEXT("仅移动值二次 TakeResult 返回 InvalidState"), MoveSecond.GetError().ErrorCode, Game::CommonErrorCodes::InvalidState);
    }

    {
        UGameInstance* DeadMidOwner = NewObject<UGameInstance>();
        auto RunningWithOwnerCoro = [&Scheduler](UGameInstance* InOwner) -> TGameCoroTask<int32> {
            co_await Game::Coro::BindContext(InOwner);
            co_await Game::Coro::WaitSeconds(Scheduler, 10.0f);
            co_return 1;
        };
        TGameCoroTask<int32> OwnerDeadTask = RunningWithOwnerCoro(DeadMidOwner);
        DeadMidOwner->MarkAsGarbage();
        const TGameResult<int32> GetAfterDead = OwnerDeadTask.GetResult();
        const TGameResult<int32> TakeAfterDead = OwnerDeadTask.TakeResult();
        TestTrue(TEXT("B-06 宿主失活后 GetResult 无死锁并返回取消失败"), GetAfterDead.IsFailure());
        TestEqual(TEXT("B-06 GetResult 错误码精确为 Cancelled"), GetAfterDead.GetError().ErrorCode, Game::CommonErrorCodes::Cancelled);
        TestTrue(TEXT("B-06 宿主失活后 TakeResult 无死锁并返回取消失败"), TakeAfterDead.IsFailure());
        TestEqual(TEXT("B-06 TakeResult 错误码精确为 Cancelled"), TakeAfterDead.GetError().ErrorCode, Game::CommonErrorCodes::Cancelled);
        OwnerDeadTask.Cancel();
    }

    {
        auto BgChildCoro = []() -> TGameCoroTask<int32> {
            co_await Game::Coro::SwitchToBackground();
            co_return 321;
        };
        std::atomic<bool> bParentResumedOnGameThread{false};
        auto ParentCoro = [&BgChildCoro, &bParentResumedOnGameThread]() -> TGameCoroTask<int32> {
            const TGameResult<int32> ChildVal = co_await BgChildCoro();
            bParentResumedOnGameThread.store(IsInGameThread(), std::memory_order_release);
            co_return ChildVal.GetValueOr(0) + 1;
        };
        TGameCoroTask<int32> ParentTask = ParentCoro();
        const double AffinityDeadline = FPlatformTime::Seconds() + 3.0;
        while (!ParentTask.IsDone() && FPlatformTime::Seconds() < AffinityDeadline) {
            FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            FPlatformProcess::Yield();
        }
        TestTrue(TEXT("MAJOR-1 父协程在 GameThread 启动后等待后台子协程顺利完成"), ParentTask.IsCompleted());
        TestTrue(TEXT("MAJOR-1 后台子协程结束后父协程自动切回 GameThread 恢复"), bParentResumedOnGameThread.load(std::memory_order_acquire));
        TestEqual(TEXT("MAJOR-1 父子协程合并结果精确为 322"), ParentTask.GetResult().GetValueOr(0), 322);
    }

    {
        auto EmptyBgValueCoro = []() -> TGameCoroTask<int32> {
            co_await Game::Coro::RunOnBackground<int32>(TFunction<int32()>());
            co_return 1;
        };
        auto EmptyBgVoidCoro = []() -> TGameCoroTask<void> {
            co_await Game::Coro::RunOnBackground<void>(TFunction<void()>());
            co_return;
        };
        TestTrue(TEXT("空值 RunOnBackground<int32> 自毁转为 Cancelled"), EmptyBgValueCoro().IsCancelled());
        TestTrue(TEXT("空 void RunOnBackground<void> 自毁转为 Cancelled"), EmptyBgVoidCoro().IsCancelled());

        auto BindNullOwnerCoro = []() -> TGameCoroTask<int32> {
            co_await Game::Coro::BindContext(nullptr);
            co_return 9;
        };
        TestTrue(TEXT("BindContext(nullptr) 立即自毁转为 Cancelled"), BindNullOwnerCoro().IsCancelled());

        TGameCoroTask<int32> AlreadyOnGtSwitch = []() -> TGameCoroTask<int32> {
            co_await Game::Coro::SwitchToGameThread();
            co_return 45;
        }();
        TestTrue(TEXT("已在 GameThread 时 SwitchToGameThread 零开销直通完成"), AlreadyOnGtSwitch.IsCompleted());
        TestEqual(TEXT("直通返回值精确为 45"), AlreadyOnGtSwitch.GetResult().GetValueOr(0), 45);

        std::atomic<bool> bRanOnBgThread{false};
        std::atomic<bool> bReturnedToGameThread{false};
        TGameCoroTask<int32> RoundTripSwitch = [&bRanOnBgThread, &bReturnedToGameThread]() -> TGameCoroTask<int32> {
            co_await Game::Coro::SwitchToBackground();
            bRanOnBgThread.store(!IsInGameThread(), std::memory_order_release);
            co_await Game::Coro::SwitchToGameThread();
            bReturnedToGameThread.store(IsInGameThread(), std::memory_order_release);
            co_return 88;
        }();
        const double RoundTripDeadline = FPlatformTime::Seconds() + 3.0;
        while (!RoundTripSwitch.IsDone() && FPlatformTime::Seconds() < RoundTripDeadline) {
            FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
            FPlatformProcess::Yield();
        }
        TestTrue(TEXT("SwitchToBackground 实际切离主线程"), bRanOnBgThread.load(std::memory_order_acquire));
        TestTrue(TEXT("从后台调用 SwitchToGameThread 后安全切回主线程"), bReturnedToGameThread.load(std::memory_order_acquire));
        TestEqual(TEXT("往返切线程协程返回值精确为 88"), RoundTripSwitch.GetResult().GetValueOr(0), 88);

        FEventRef BgBlockStarted(EEventMode::AutoReset);
        FEventRef BgBlockRelease(EEventMode::ManualReset);
        TGameCoroTask<int32> CancelMidRunOnBg = [&BgBlockStarted, &BgBlockRelease]() -> TGameCoroTask<int32> {
            const int32 Val = co_await Game::Coro::RunOnBackground<int32>([&BgBlockStarted, &BgBlockRelease]() {
                BgBlockStarted->Trigger();
                BgBlockRelease->Wait(3000);
                return 999;
            });
            co_return Val;
        }();
        TestTrue(TEXT("RunOnBackground 阻塞任务已进入工作线程"), BgBlockStarted->Wait(2000));
        TestTrue(TEXT("运行期 Cancel 首次返回 true"), CancelMidRunOnBg.Cancel());
        TestFalse(TEXT("重复 Cancel 已取消任务返回 false"), CancelMidRunOnBg.Cancel());
        BgBlockRelease->Trigger();
        FGameThreadTaskRunner::FlushInFlightTasks(2.0);
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
        TestTrue(TEXT("RunOnBackground 阻塞结束后已取消任务安全收尾"), CancelMidRunOnBg.IsCancelled());
        TestFalse(TEXT("已完成/已取消任务再次 Cancel 返回 false"), CancelMidRunOnBg.Cancel());
        RoundTripSwitch.WhenCompleted(nullptr);

        FCancellationTokenSource PreAbortCts;
        TGameCoroTask<void> PreAbortWaitSec = [&Scheduler, &PreAbortCts]() -> TGameCoroTask<void> {
            co_await Game::Coro::BindCancellationToken(PreAbortCts.GetToken());
            PreAbortCts.Cancel();
            co_await Game::Coro::WaitSeconds(Scheduler, 1.0f);
        }();
        TGameCoroTask<void> PreAbortWaitUntil = [&Scheduler, &PreAbortCts]() -> TGameCoroTask<void> {
            co_await Game::Coro::BindCancellationToken(PreAbortCts.GetToken());
            co_await Game::Coro::WaitUntil(Scheduler, 0.1f, []() { return false; });
        }();
        TGameCoroTask<void> PreAbortNextFrame = [&Scheduler, &PreAbortCts]() -> TGameCoroTask<void> {
            co_await Game::Coro::BindCancellationToken(PreAbortCts.GetToken());
            co_await Game::Coro::NextFrame(Scheduler);
        }();
        TGameCoroTask<void> PreAbortYieldSlice = [&PreAbortCts]() -> TGameCoroTask<void> {
            FTimeSliceScheduler LocalSlice;
            co_await Game::Coro::BindCancellationToken(PreAbortCts.GetToken());
            co_await Game::Coro::YieldTimeSlice(LocalSlice);
        }();
        TestTrue(TEXT("WaitSeconds 在已取消守卫点原地自毁转为 Cancelled"), PreAbortWaitSec.IsCancelled());
        TestTrue(TEXT("WaitUntil 在已取消守卫点原地自毁转为 Cancelled"), PreAbortWaitUntil.IsCancelled());
        TestTrue(TEXT("NextFrame 在已取消守卫点原地自毁转为 Cancelled"), PreAbortNextFrame.IsCancelled());
        TestTrue(TEXT("YieldTimeSlice 在已取消守卫点原地自毁转为 Cancelled"), PreAbortYieldSlice.IsCancelled());

        TGameCoroTask<int32> BgInitiatedCoro = Async(EAsyncExecution::ThreadPool, []() {
            return []() -> TGameCoroTask<int32> {
                const int32 BgRes = co_await Game::Coro::RunOnBackground<int32>([]() {
                    return 64;
                });
                co_return BgRes + 1;
            }();
        }).Get();
        const double BgInitDeadline = FPlatformTime::Seconds() + 3.0;
        while (!BgInitiatedCoro.IsDone() && FPlatformTime::Seconds() < BgInitDeadline) {
            FPlatformProcess::Yield();
        }
        TestTrue(TEXT("后台线程发起的 RunOnBackground 协程在同线程就地恢复并完成"), BgInitiatedCoro.IsCompleted());
        TestEqual(TEXT("后台线程发起的 RunOnBackground 结果精确为 65"), BgInitiatedCoro.GetResult().GetValueOr(0), 65);

        const TSharedRef<TGameCoroState<void>, ESPMode::ThreadSafe> CancelledState = PreAbortWaitSec.GetSharedState();
        CancelledState->AddCompletionCallback(nullptr);
        TestFalse(TEXT("已取消终态再次 MarkCancelled 返回 false"), CancelledState->MarkCancelled());
        CancelledState->SetCompleted();
        TestTrue(TEXT("已取消终态尝试 SetCompleted 仍保持 Cancelled"), CancelledState->GetStatus() == EGameCoroStatus::Cancelled);
        TestFalse(TEXT("已取消终态 RequestCancel 返回 false"), CancelledState->RequestCancel());
    }

    return true;
}

#endif // WITH_AUTOMATION_TESTS
