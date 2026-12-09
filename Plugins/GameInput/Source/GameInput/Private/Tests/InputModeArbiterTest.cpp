/**
 * @file InputModeArbiterTest.cpp
 * @brief FInputModeArbiter 纯策略内核全分支自动化单元测试
 */

#include "Mode/FInputModeArbiter.h"

#if WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputModeArbiterPolicyTest,
    "Game.Input.Mode.ArbiterPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证输入模式仲裁器的基础回落、优先级竞争、同级 LIFO、Dirty Diff 与重放失效语义
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputModeArbiterPolicyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FInputModeArbiter Arbiter;
    const FGameInputModeState BaseGameOnly = FGameInputModeDesc::GameOnly().State;
    Arbiter.SetBaseMode(BaseGameOnly);
    TestTrue(TEXT("GetBaseMode 与设置一致"), Arbiter.GetBaseMode() == BaseGameOnly);
    TestFalse(TEXT("越界模式句柄释放返回 false"), Arbiter.Release(FInputModeHandle(999u, 1u)));
    TestFalse(TEXT("无效模式句柄校验返回 false"), Arbiter.IsHandleActive(FInputModeHandle()));
    TestFalse(TEXT("越界模式句柄校验返回 false"), Arbiter.IsHandleActive(FInputModeHandle(999u, 1u)));

    FGameInputModeState Evaluated;
    TestTrue(TEXT("首次 EvaluateIfChanged 触发 Dirty Diff"), Arbiter.EvaluateIfChanged(Evaluated));
    TestEqual(TEXT("空栈回落至 GameOnly"), Evaluated.Mode, EGameInputMode::GameOnly);
    TestFalse(TEXT("未变化时再次 EvaluateIfChanged 返回 false"), Arbiter.EvaluateIfChanged(Evaluated));

    const FInputModeHandle MenuA = Arbiter.Acquire(FGameInputModeDesc::GameAndUI(300, TEXT("MenuA")));
    TestTrue(TEXT("MenuA 句柄有效"), Arbiter.IsHandleActive(MenuA));
    TestTrue(TEXT("推入 MenuA 产生变化"), Arbiter.EvaluateIfChanged(Evaluated));
    TestEqual(TEXT("合成模式切为 GameAndUI"), Evaluated.Mode, EGameInputMode::GameAndUI);
    TestTrue(TEXT("显示鼠标光标"), Evaluated.bShowMouseCursor);

    FGameInputModeDesc SamePriorityB = FGameInputModeDesc::UIOnly(300, TEXT("PanelB"));
    const FInputModeHandle PanelB = Arbiter.Acquire(SamePriorityB);
    TestTrue(TEXT("同优先级后进 PanelB 胜出（LIFO）"), Arbiter.EvaluateIfChanged(Evaluated));
    TestEqual(TEXT("同级 LIFO 合成模式为 UIOnly"), Evaluated.Mode, EGameInputMode::UIOnly);
    TestTrue(TEXT("UIOnly 默认忽略移动输入"), Evaluated.bIgnoreMoveInput);

    const FInputModeHandle LowPriorityC = Arbiter.Acquire(FGameInputModeDesc::GameOnly(100, TEXT("LowC")));
    TestFalse(TEXT("压入低优先级租约不改变当前合成结果（Dirty Diff 拦截）"), Arbiter.EvaluateIfChanged(Evaluated));
    TestEqual(TEXT("活跃租约总数应为 3"), Arbiter.GetActiveLeaseCount(), 3);

    TestTrue(TEXT("释放 PanelB 成功"), Arbiter.Release(PanelB));
    TestFalse(TEXT("重复释放 PanelB 返回 false"), Arbiter.Release(PanelB));
    TestFalse(TEXT("释放无效句柄返回 false"), Arbiter.Release(FInputModeHandle()));

    TestTrue(TEXT("释放 PanelB 后回落至 MenuA"), Arbiter.EvaluateIfChanged(Evaluated));
    TestEqual(TEXT("回落模式为 GameAndUI"), Evaluated.Mode, EGameInputMode::GameAndUI);

    Arbiter.InvalidateCommittedState();
    TestTrue(TEXT("InvalidateCommittedState 后即使状态未变也重新输出"), Arbiter.EvaluateIfChanged(Evaluated));

    TestTrue(TEXT("释放 MenuA 成功"), Arbiter.Release(MenuA));
    TestTrue(TEXT("释放 MenuA 后回落至 LowC"), Arbiter.EvaluateIfChanged(Evaluated));
    TestEqual(TEXT("LowC 模式为 GameOnly"), Evaluated.Mode, EGameInputMode::GameOnly);

    TestTrue(TEXT("释放 LowC 成功"), Arbiter.Release(LowPriorityC));
    TestFalse(TEXT("LowC 与 BaseGameOnly 字段完全一致故不触发额外下发"), Arbiter.EvaluateIfChanged(Evaluated));

    const FGameInputModeDesc CinematicDesc = FGameInputModeDesc::Cinematic(450, TEXT("Cutscene"));
    const FInputModeHandle CinematicHandle = Arbiter.Acquire(CinematicDesc);
    TestTrue(TEXT("过场模式句柄有效"), Arbiter.IsHandleActive(CinematicHandle));
    TestTrue(TEXT("Cinematic 切入触发变更"), Arbiter.EvaluateIfChanged(Evaluated));
    TestTrue(TEXT("Cinematic 忽略移动与视角且隐藏光标"), Evaluated.bIgnoreMoveInput && Evaluated.bIgnoreLookInput && !Evaluated.bShowMouseCursor);

    {
        FInputModeArbiter OrderArbiter;
        const FInputModeHandle EarlyFirst = OrderArbiter.Acquire(FGameInputModeDesc::GameOnly(300, TEXT("Early1")));
        const FInputModeHandle EarlySecond = OrderArbiter.Acquire(FGameInputModeDesc::GameAndUI(300, TEXT("Early2")));
        TestTrue(TEXT("释放首位记录触发 swap-remove"), OrderArbiter.Release(EarlyFirst));
        const FInputModeHandle NewerInSlot0 = OrderArbiter.Acquire(FGameInputModeDesc::UIOnly(300, TEXT("NewerInSlot0")));
        TestTrue(TEXT("稠密数组高序号在前低序号在后时仍正确由高序号胜出"), OrderArbiter.EvaluateIfChanged(Evaluated));
        TestEqual(TEXT("高序号 UIOnly 胜出"), Evaluated.Mode, EGameInputMode::UIOnly);
        OrderArbiter.Release(EarlySecond);
        OrderArbiter.Release(NewerInSlot0);
    }

    Arbiter.Reset();
    TestEqual(TEXT("Reset 后租约数归零"), Arbiter.GetActiveLeaseCount(), 0);
    TestFalse(TEXT("TSlotMap Reset 后旧过场句柄自动代际失效"), Arbiter.IsHandleActive(CinematicHandle));
    TestTrue(TEXT("Reset 后 EvaluateIfChanged 重新触发回落"), Arbiter.EvaluateIfChanged(Evaluated));
    TestFalse(TEXT("回落到基础状态不再忽略移动"), Evaluated.bIgnoreMoveInput);
    return true;
}

#endif
