/**
 * @file FNotificationDispatcherTest.cpp
 * @brief FNotificationDispatcher FIFO 通知调度器与重入排空单元测试
 */

#include "Listener/FNotificationDispatcher.h"

#if WITH_AUTOMATION_TESTS

#include "Async/Async.h"
#include "HAL/Event.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FNotificationDispatcherOrderingTest,
    "Game.Core.Listener.NotificationDispatcher.OrderingAndReentrant",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证实例化调度器的顺序出队、重入追加不嵌套递归、空回调过滤以及跨线程提交保序
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FNotificationDispatcherOrderingTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FNotificationDispatcher Dispatcher;
    TestFalse(TEXT("空回调 Enqueue 返回 false"), Dispatcher.Enqueue(nullptr));

    TArray<int32> ExecutionOrder;
    const bool bFirstDrainer = Dispatcher.Enqueue([&Dispatcher, &ExecutionOrder]() {
        ExecutionOrder.Add(1);
        const bool bReentrantDrainer = Dispatcher.Enqueue([&ExecutionOrder]() {
            ExecutionOrder.Add(3);
        });
        ExecutionOrder.Add(bReentrantDrainer ? -1 : 2);
    });

    TestTrue(TEXT("首个入队者当选为唯一 Drainer"), bFirstDrainer);
    Dispatcher.Drain();

    TestEqual(TEXT("重入追加的通知被同一 Drainer 拉平执行完毕"), ExecutionOrder.Num(), 3);
    if (ExecutionOrder.Num() == 3) {
        TestEqual(TEXT("第 1 步执行外层首项"), ExecutionOrder[0], 1);
        TestEqual(TEXT("第 2 步重入 Enqueue 未抢占 Drainer 资格"), ExecutionOrder[1], 2);
        TestEqual(TEXT("第 3 步严格 FIFO 排空重入项"), ExecutionOrder[2], 3);
    }

    FNotificationDispatcher MultiThreadDispatcher;
    TArray<int32> ThreadLog;
    FEventRef InDrainStarted(EEventMode::AutoReset);
    FEventRef AllowDrainFinish(EEventMode::ManualReset);

    const bool bMainDrainer = MultiThreadDispatcher.Enqueue([&ThreadLog, &InDrainStarted, &AllowDrainFinish]() {
        InDrainStarted->Trigger();
        AllowDrainFinish->Wait(2000);
        ThreadLog.Add(10);
    });
    TestTrue(TEXT("主线程获得 Drainer 身份"), bMainDrainer);

    TFuture<bool> WorkerEnqueue = Async(EAsyncExecution::Thread, [&MultiThreadDispatcher, &InDrainStarted, &ThreadLog, &AllowDrainFinish]() {
        InDrainStarted->Wait(2000);
        const bool bWorkerBecameDrainer = MultiThreadDispatcher.Enqueue([&ThreadLog]() {
            ThreadLog.Add(20);
        });
        AllowDrainFinish->Trigger();
        return bWorkerBecameDrainer;
    });

    MultiThreadDispatcher.Drain();
    TestFalse(TEXT("排空期间并发入队的工作线程不当选为第二个 Drainer"), WorkerEnqueue.Get());
    TestEqual(TEXT("跨线程入队项严格按提交顺序被单队列排空"), ThreadLog.Num(), 2);
    if (ThreadLog.Num() == 2) {
        TestEqual(TEXT("先提交项 10 先执行"), ThreadLog[0], 10);
        TestEqual(TEXT("后提交项 20 后执行"), ThreadLog[1], 20);
    }

    FNotificationDispatcher IsolatedDispatcher;
    int32 PingFirst = 0;
    int32 PingSecond = 0;
    if (MultiThreadDispatcher.Enqueue([&PingFirst]() { ++PingFirst; })) {
        MultiThreadDispatcher.Drain();
    }
    if (IsolatedDispatcher.Enqueue([&PingSecond]() { ++PingSecond; })) {
        IsolatedDispatcher.Drain();
    }
    TestEqual(TEXT("多个独立调度器实例互不干扰且各自排空完成"), PingFirst, 1);
    TestEqual(TEXT("第二独立调度器实例各自排空完成"), PingSecond, 1);

    return true;
}

#endif // WITH_AUTOMATION_TESTS
