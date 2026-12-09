/**
 * @file InputBufferQueueTest.cpp
 * @brief FInputBufferQueue 独立纯 C++ 缓冲队列全分支自动化单元测试
 */

#include "Buffer/FInputBufferQueue.h"

#if WITH_AUTOMATION_TESTS

#include <limits>

#include "GameplayTagsManager.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputBufferQueuePolicyTest,
    "Game.Input.Buffer.QueuePolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证输入缓冲队列的载荷保留、精确消费、优先级消费、满容淘汰与 RealTime/WorldTime 隔离
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputBufferQueuePolicyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    const FGameplayTag DodgeTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Buffer.Dodge")));
    const FGameplayTag AttackTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Buffer.Attack")));
    const FGameplayTag UltimateTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Buffer.Ultimate")));
    const FGameplayTag JumpTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Buffer.Jump")));

    FInputBufferQueue Queue(2);
    TestEqual(TEXT("初始最大容量应为 2"), Queue.GetMaxCapacity(), 2);

    TestFalse(TEXT("无效 Tag 入队失败"), Queue.BufferAction(FGameplayTag(), 1.0, 0.2, 10, FInputActionValue(true)));
    TestFalse(TEXT("零窗口期入队失败"), Queue.BufferAction(DodgeTag, 1.0, 0.0, 10, FInputActionValue(true)));
    TestFalse(
        TEXT("NaN 时间戳入队失败"),
        Queue.BufferAction(DodgeTag, std::numeric_limits<double>::quiet_NaN(), 0.2, 10, FInputActionValue(true))
    );

    const FInputActionValue DodgeDir(FVector2D(-0.8f, 0.6f));
    TestTrue(TEXT("Dodge 入队成功"), Queue.BufferAction(DodgeTag, 10.0, 0.20, 10, DodgeDir, EGameInputClockMode::RealTime));
    TestTrue(TEXT("Attack 入队成功"), Queue.BufferAction(AttackTag, 10.02, 0.20, 5, FInputActionValue(true), EGameInputClockMode::RealTime));
    TestEqual(TEXT("同 Tag 刷新不增加条目数"), Queue.Num(), 2);
    TestTrue(
        TEXT("同 Tag 刷新窗口与载荷"),
        Queue.BufferAction(AttackTag, 10.05, 0.20, 5, FInputActionValue(2.0f), EGameInputClockMode::RealTime)
    );
    TestEqual(TEXT("刷新后仍为 2 条"), Queue.Num(), 2);

    TestFalse(
        TEXT("容量满时低优先级 Jump(1) 被现有更高优先级条目拒绝"),
        Queue.BufferAction(JumpTag, 10.06, 0.20, 1, FInputActionValue(true), EGameInputClockMode::RealTime)
    );
    TestTrue(
        TEXT("容量满时高优先级 Ultimate(50) 淘汰优先级最低的 Attack(5)"),
        Queue.BufferAction(UltimateTag, 10.07, 0.20, 50, FInputActionValue(true), EGameInputClockMode::RealTime)
    );
    TestEqual(TEXT("淘汰后队内保持 2 条"), Queue.Num(), 2);

    FBufferedInputEntry OutEntry;
    TestFalse(TEXT("无效 Tag 精确消费返回 false"), Queue.ConsumeAction(FGameplayTag(), 10.08, OutEntry));
    TestFalse(TEXT("空允许集合 ConsumeBestAction 返回 false"), Queue.ConsumeBestAction(FGameplayTagContainer(), 10.08, OutEntry));
    TestFalse(TEXT("空允许集合 PeekBestAction 返回 false"), Queue.PeekBestAction(FGameplayTagContainer(), 10.08, OutEntry));
    TestEqual(TEXT("NaN 时间 PurgeExpired 返回 0"), Queue.PurgeExpired(std::numeric_limits<double>::quiet_NaN()), 0);
    TestEqual(TEXT("无效 Tag ClearAction 返回 0"), Queue.ClearAction(FGameplayTag()), 0);
    TestFalse(TEXT("被淘汰的 Attack 无法再被精确消费"), Queue.ConsumeAction(AttackTag, 10.08, OutEntry));
    TestTrue(TEXT("精确按 Tag 消费 Dodge 成功"), Queue.ConsumeAction(DodgeTag, 10.08, OutEntry));
    TestTrue(
        TEXT("消费出的 Dodge 完整保留按下瞬间摇杆向量"),
        OutEntry.ActionValue.Get<FVector2D>().Equals(FVector2D(-0.8f, 0.6f), 0.001f)
    );

    FGameplayTagContainer AllowedTags;
    AllowedTags.AddTag(DodgeTag);
    AllowedTags.AddTag(UltimateTag);
    TestTrue(TEXT("PeekBestAction 找到 Ultimate"), Queue.PeekBestAction(AllowedTags, 10.09, OutEntry));
    TestEqual(TEXT("Peek 后条目仍在队内"), Queue.Num(), 1);
    TestTrue(TEXT("ConsumeBestAction 消费 Ultimate 成功"), Queue.ConsumeBestAction(AllowedTags, 10.09, OutEntry));
    TestEqual(TEXT("消费后队列清空"), Queue.Num(), 0);
    TestFalse(TEXT("空队列 ConsumeBestAction 返回 false"), Queue.ConsumeBestAction(AllowedTags, 10.10, OutEntry));
    TestFalse(TEXT("空队列 PeekBestAction 返回 false"), Queue.PeekBestAction(AllowedTags, 10.10, OutEntry));

    Queue.BufferAction(AttackTag, 15.0, 0.5, 5, FInputActionValue(1.0f));
    Queue.BufferAction(DodgeTag, 15.05, 0.02, 10, FInputActionValue(1.0f));
    Queue.BufferAction(UltimateTag, 15.1, 0.5, 10, FInputActionValue(2.0f));
    TestTrue(TEXT("同优先级 ConsumeBestAction 跳过不匹配与已过期条目，优先消费最新入队的 Ultimate"), Queue.ConsumeBestAction(AllowedTags, 15.2, OutEntry));
    TestEqual(TEXT("同级最新胜出应为 Ultimate"), OutEntry.ActionTag, UltimateTag);
    Queue.ClearAll();

    TestTrue(
        TEXT("WorldTime 条目入队成功"),
        Queue.BufferAction(AttackTag, 5.0, 0.15, 10, FInputActionValue(true), EGameInputClockMode::WorldTime)
    );
    TestTrue(
        TEXT("RealTime 条目入队成功"),
        Queue.BufferAction(DodgeTag, 100.0, 0.20, 10, FInputActionValue(true), EGameInputClockMode::RealTime)
    );

    TestTrue(
        TEXT("WorldTime 在局部顿帧下时间几乎停滞，RealTime 仍按各自时钟独立判定不互相误删"),
        Queue.PeekBestAction(AllowedTags, 100.10, OutEntry, EGameInputClockMode::RealTime)
    );
    TestFalse(
        TEXT("WorldTime 超时后在 WorldTime 时钟下自动过期"),
        Queue.ConsumeAction(AttackTag, 5.20, OutEntry, EGameInputClockMode::WorldTime)
    );
    TestTrue(
        TEXT("RealTime 条目依然有效可消费"),
        Queue.ConsumeAction(DodgeTag, 100.15, OutEntry, EGameInputClockMode::RealTime)
    );

    Queue.SetMaxCapacity(4);
    Queue.BufferAction(AttackTag, 200.0, 1.0, 5, FInputActionValue(true));
    Queue.BufferAction(DodgeTag, 200.1, 1.0, 5, FInputActionValue(true));
    Queue.BufferAction(UltimateTag, 200.2, 1.0, 5, FInputActionValue(true));
    Queue.SetMaxCapacity(1);
    TestEqual(TEXT("缩容至 1 后仅保留最新条目"), Queue.Num(), 1);
    TestTrue(TEXT("同优先级缩容淘汰最早条目后保留 Ultimate"), Queue.ConsumeAction(UltimateTag, 200.3, OutEntry));

    Queue.BufferAction(AttackTag, 200.0, 1.0, 5, FInputActionValue(true));
    TestEqual(TEXT("ClearAction 移除 1 条"), Queue.ClearAction(AttackTag), 1);
    Queue.BufferAction(DodgeTag, 200.0, 1.0, 5, FInputActionValue(true));
    Queue.ClearAll();
    TestEqual(TEXT("ClearAll 后队内归零"), Queue.Num(), 0);
    return true;
}

#endif
