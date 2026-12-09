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
        TEXT("NaN 窗口期入队失败"),
        Queue.BufferAction(DodgeTag, 1.0, std::numeric_limits<double>::quiet_NaN(), 10, FInputActionValue(true))
    );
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
    TestFalse(
        TEXT("NaN 时间精确消费返回 false"),
        Queue.ConsumeAction(DodgeTag, std::numeric_limits<double>::quiet_NaN(), OutEntry)
    );
    TestFalse(
        TEXT("异时钟精确消费相同 Tag 返回 false"),
        Queue.ConsumeAction(DodgeTag, 10.08, OutEntry, EGameInputClockMode::WorldTime)
    );
    TestFalse(TEXT("空允许集合 ConsumeBestAction 返回 false"), Queue.ConsumeBestAction(FGameplayTagContainer(), 10.08, OutEntry));
    TestFalse(
        TEXT("NaN 时间 ConsumeBestAction 返回 false"),
        Queue.ConsumeBestAction(FGameplayTagContainer(DodgeTag), std::numeric_limits<double>::quiet_NaN(), OutEntry)
    );
    TestFalse(TEXT("空允许集合 PeekBestAction 返回 false"), Queue.PeekBestAction(FGameplayTagContainer(), 10.08, OutEntry));
    TestFalse(
        TEXT("NaN 时间 PeekBestAction 返回 false"),
        Queue.PeekBestAction(FGameplayTagContainer(DodgeTag), std::numeric_limits<double>::quiet_NaN(), OutEntry)
    );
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

    Queue.SetMaxCapacity(2);
    TestTrue(
        TEXT("混用时钟淘汰验证：先入队高时间戳 RealTime 条目"),
        Queue.BufferAction(AttackTag, 100.0, 1.0, 10, FInputActionValue(true), EGameInputClockMode::RealTime)
    );
    TestTrue(
        TEXT("混用时钟淘汰验证：后入队低数值 WorldTime 条目"),
        Queue.BufferAction(DodgeTag, 5.0, 1.0, 10, FInputActionValue(true), EGameInputClockMode::WorldTime)
    );
    TestTrue(
        TEXT("同优先级满容入队新动作时应按 Sequence 淘汰最先入队的 RealTime 条目"),
        Queue.BufferAction(UltimateTag, 100.1, 1.0, 10, FInputActionValue(true), EGameInputClockMode::RealTime)
    );
    TestFalse(TEXT("更早入队的 Attack(RealTime) 已被正确淘汰"), Queue.ConsumeAction(AttackTag, 100.2, OutEntry, EGameInputClockMode::RealTime));
    TestTrue(TEXT("后入队的 Dodge(WorldTime) 仍保留在队列中"), Queue.ConsumeAction(DodgeTag, 5.1, OutEntry, EGameInputClockMode::WorldTime));
    Queue.ClearAll();

    Queue.BufferAction(AttackTag, 20.0, 1.0, 10, FInputActionValue(true));
    Queue.BufferAction(DodgeTag, 20.0, 1.0, 10, FInputActionValue(true));
    TestTrue(TEXT("同帧同时间戳同优先级消费按 Sequence 稳定选中后入队的 Dodge"), Queue.ConsumeBestAction(AllowedTags, 20.1, OutEntry));
    TestEqual(TEXT("同帧同级最新胜出为 DodgeTag"), OutEntry.ActionTag, DodgeTag);

    Queue.BufferAction(DodgeTag, 21.0, 1.0, 5, FInputActionValue(true));
    Queue.BufferAction(UltimateTag, 21.0, 1.0, 20, FInputActionValue(true));
    TestTrue(TEXT("高优先级后入队条目胜过先入队低优先级条目"), Queue.ConsumeBestAction(AllowedTags, 21.1, OutEntry));
    TestEqual(TEXT("高优先级 UltimateTag 胜出"), OutEntry.ActionTag, UltimateTag);
    Queue.ClearAll();

    Queue.BufferAction(DodgeTag, 30.0, 0.05, 50, FInputActionValue(true));
    Queue.BufferAction(UltimateTag, 30.0, 1.0, 10, FInputActionValue(true));
    TestTrue(TEXT("PeekBestAction 跳过已过期条目选中有效低优先级条目"), Queue.PeekBestAction(AllowedTags, 30.1, OutEntry));
    TestEqual(TEXT("PeekBestAction 跳过过期后命中 UltimateTag"), OutEntry.ActionTag, UltimateTag);
    TestEqual(TEXT("ClearAction 跳过不匹配条目并精确清理目标标签"), Queue.ClearAction(UltimateTag), 1);
    Queue.ClearAll();

    Queue.SetMaxCapacity(3);
    Queue.BufferAction(AttackTag, 40.0, 1.0, 10, FInputActionValue(true));
    Queue.BufferAction(DodgeTag, 40.1, 1.0, 10, FInputActionValue(true));
    Queue.BufferAction(JumpTag, 40.2, 1.0, 10, FInputActionValue(true));
    Queue.ClearAction(AttackTag);
    Queue.BufferAction(UltimateTag, 40.3, 1.0, 10, FInputActionValue(true));
    Queue.ClearAction(DodgeTag);
    Queue.BufferAction(AttackTag, 40.4, 1.0, 10, FInputActionValue(true));
    Queue.BufferAction(DodgeTag, 40.5, 1.0, 10, FInputActionValue(true));
    TestTrue(TEXT("无序槽位同优先级满容淘汰最早 Sequence 的 JumpTag"), Queue.Num() == 3);
    TestFalse(TEXT("JumpTag 已被 FindVictimIndex 选中淘汰"), Queue.ConsumeAction(JumpTag, 40.6, OutEntry));

    Queue.ClearAll();
    Queue.SetMaxCapacity(4);
    Queue.BufferAction(UltimateTag, 50.0, 1.0, 10, FInputActionValue(true));
    Queue.BufferAction(DodgeTag, 50.1, 1.0, 10, FInputActionValue(true));
    Queue.ClearAction(UltimateTag);
    Queue.BufferAction(JumpTag, 50.2, 1.0, 10, FInputActionValue(true));
    Queue.BufferAction(UltimateTag, 50.3, 1.0, 5, FInputActionValue(true));
    Queue.ClearAction(JumpTag);
    Queue.BufferAction(AttackTag, 50.4, 1.0, 10, FInputActionValue(true));
    AllowedTags.AddTag(JumpTag);
    AllowedTags.AddTag(AttackTag);
    TestTrue(TEXT("无序槽位 FindBestMatchIndex 同时存在低优先级与低序号候选时仍选最新高优先级"), Queue.ConsumeBestAction(AllowedTags, 50.5, OutEntry));
    TestEqual(TEXT("FindBestMatchIndex 正确选中 AttackTag"), OutEntry.ActionTag, AttackTag);
    return true;
}

#endif
