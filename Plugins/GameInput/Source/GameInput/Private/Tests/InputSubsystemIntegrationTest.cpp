/**
 * @file InputSubsystemIntegrationTest.cpp
 * @brief UGameInputSubsystem 与 UGameInputDeviceSubsystem 生命周期、模式驱动、分屏及 RAII 集成测试
 */

#include "Blueprint/UGameInputBlueprintLibrary.h"
#include "Device/FGameInputPreprocessor.h"
#include "Tests/GameInputTestUtils.h"
#include "Tests/UGameInputTestReceiver.h"

#if WITH_AUTOMATION_TESTS

#include "EnhancedInputSubsystems.h"
#include "Framework/Application/SlateApplication.h"
#include "GameplayTagsManager.h"
#include "Input/Events.h"
#include "InputMappingContext.h"
#include "Misc/AutomationTest.h"

using Game::Input::Test::FScopedTestInputWorld;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputSubsystemLifecycleTest,
    "Game.Input.System.SubsystemLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 RAII 令牌移动/释放、蓝图宿主弱引用自动回收、PC 重建重放、应急复位与调试快照
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputSubsystemLifecycleTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FScopedTestInputWorld TestWorld(FName(TEXT("GameInputLifecycleWorld")), true);
    TestTrue(TEXT("测试世界与本地玩家子系统就绪"), TestWorld.IsValid());
    if (!TestWorld.IsValid()) {
        return false;
    }

    UGameInputSubsystem* InputSub = TestWorld.GetInputSubsystem(0);
    APlayerController* FirstPC = TestWorld.GetPlayerController(0);
    TestNull(TEXT("空 LocalPlayer 获取子系统返回 nullptr"), UGameInputSubsystem::Get(nullptr));
    TestNull(TEXT("空 PlayerController 获取子系统返回 nullptr"), UGameInputSubsystem::GetFromController(nullptr));
    TestEqual(
        TEXT("GetGameInputSubsystem 蓝图库解析一致"),
        UGameInputBlueprintLibrary::GetGameInputSubsystem(FirstPC),
        InputSub
    );
    TestFalse(
        TEXT("空上下文 AcquireContext 返回无效令牌"),
        InputSub->AcquireContext(nullptr, EGameInputContextLayer::BaseGameplay).IsValid()
    );
    TestFalse(
        TEXT("空宿主 AcquireContextForOwner 返回无效句柄"),
        InputSub->AcquireContextForOwner(nullptr, nullptr).IsValid()
    );
    TestFalse(
        TEXT("空宿主 SuspendLayersUpToForOwner 返回无效句柄"),
        InputSub->SuspendLayersUpToForOwner(nullptr, EGameInputContextLayer::UIMenu).IsValid()
    );
    TestFalse(
        TEXT("空宿主 AcquireInputModeForOwner 返回无效句柄"),
        InputSub->AcquireInputModeForOwner(nullptr, FGameInputModeDesc::GameOnly()).IsValid()
    );

    UInputMappingContext* ContextA = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());
    UInputMappingContext* ContextB = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());

    {
        FInputContextToken TokenA = InputSub->AcquireContext(ContextA, EGameInputContextLayer::BaseGameplay, 0, TEXT("Hero"));
        FInputContextToken TokenAMoved = MoveTemp(TokenA);
        TestTrue(TEXT("移动后源令牌已置空"), TokenA.IsReleased());
        TestTrue(TEXT("目标令牌有效"), TokenAMoved.IsValid());
        TestTrue(TEXT("operator bool 为 true"), static_cast<bool>(TokenAMoved));
        TestTrue(TEXT("GetHandle 有效"), TokenAMoved.GetHandle().IsValid());

        FInputContextToken TokenB = InputSub->AcquireContext(ContextB, EGameInputContextLayer::LocomotionOverride, 0, TEXT("Ride"));
        TokenB = MoveTemp(TokenAMoved);
        TestTrue(TEXT("移动赋值后 TokenB 接管 TokenAMoved"), TokenB.IsValid());

        FInputLayerSuspendToken SuspendToken = InputSub->SuspendLayersUpTo(EGameInputContextLayer::CombatOverride);
        FInputLayerSuspendToken SuspendMovedCtor = MoveTemp(SuspendToken);
        TestTrue(TEXT("层屏障移动构造后源令牌已置空"), SuspendToken.IsReleased());
        FInputLayerSuspendToken SuspendMoved = InputSub->SuspendLayersUpTo(EGameInputContextLayer::BaseGameplay);
        SuspendMoved = MoveTemp(SuspendMovedCtor);
        TestTrue(TEXT("层屏障移动赋值有效"), SuspendMoved.IsValid());
        TestTrue(TEXT("层屏障 operator bool 为 true"), static_cast<bool>(SuspendMoved));
        TestTrue(TEXT("层屏障 GetHandle 有效"), SuspendMoved.GetHandle().IsValid());

        FInputContextToken TokenHighPriority = InputSub->AcquireContext(ContextA, EGameInputContextLayer::ModalDialog, 10, TEXT("ModalCtx"));
        TestTrue(TEXT("高优先级叠加同 IMC 有效"), TokenHighPriority.IsValid());
        TokenHighPriority.Release();

        const FGameInputDebugSnapshot SnapshotDuringSuspend = InputSub->BuildDebugSnapshot();
        TestTrue(TEXT("调试快照显示存在层屏蔽"), SnapshotDuringSuspend.bHasLayerSuspend);
        TestEqual(TEXT("快照统计 1 个上下文条目"), SnapshotDuringSuspend.ActiveContexts.Num(), 1);
        TestTrue(TEXT("ContextA 在屏蔽期内 bSuspended 为 true"), SnapshotDuringSuspend.ActiveContexts[0].bSuspended);

        SuspendMoved.Release();
        SuspendMoved.Release();
        TestFalse(TEXT("释放层屏障后不再有效"), SuspendMoved.IsValid());

        const FGameInputDebugSnapshot SnapshotResumed = InputSub->BuildDebugSnapshot();
        TestFalse(TEXT("层屏障解除后 ContextA 恢复活跃"), SnapshotResumed.ActiveContexts[0].bSuspended);
    }

    TestEqual(TEXT("离开作用域后 RAII 令牌自动释放，上下文清零"), InputSub->BuildDebugSnapshot().ActiveContexts.Num(), 0);

    UObject* EphemeralOwner = NewObject<UGameInputTestReceiver>(TestWorld.GetGameInstance());
    const FGameInputBlueprintHandle BpContextHandle = InputSub->AcquireContextForOwner(
        EphemeralOwner,
        ContextB,
        EGameInputContextLayer::UIMenu,
        0,
        TEXT("BpMenu")
    );
    const FGameInputBlueprintHandle BpModeHandle = InputSub->AcquireInputModeForOwner(
        EphemeralOwner,
        UGameInputBlueprintLibrary::MakeGameAndUIModeDesc(300, TEXT("BpMenu"))
    );
    const FGameInputBlueprintHandle BpSuspendHandle = InputSub->SuspendLayersUpToForOwner(
        EphemeralOwner,
        EGameInputContextLayer::SystemOverlay
    );
    TestTrue(TEXT("蓝图句柄有效"), UGameInputBlueprintLibrary::IsBlueprintHandleValid(BpContextHandle));
    TestTrue(TEXT("蓝图屏蔽句柄有效"), UGameInputBlueprintLibrary::IsBlueprintHandleValid(BpSuspendHandle));
    TestTrue(TEXT("蓝图模式句柄有效"), UGameInputBlueprintLibrary::IsBlueprintHandleValid(BpModeHandle));
    TestFalse(TEXT("空蓝图句柄校验返回 false"), UGameInputBlueprintLibrary::IsBlueprintHandleValid(FGameInputBlueprintHandle()));

    EphemeralOwner->MarkAsGarbage();
    const int32 CleanedCount = InputSub->CleanupExpiredOwnerLeases();
    TestEqual(TEXT("过期蓝图宿主弱引用被自动回收 3 份租约"), CleanedCount, 3);
    TestEqual(TEXT("回收后模式回落到 GameOnly"), InputSub->GetCurrentModeState().Mode, EGameInputMode::GameOnly);

    const FGameInputBlueprintHandle ManualCtx = InputSub->AcquireContextForOwner(
        TestWorld.GetGameInstance(),
        ContextA,
        EGameInputContextLayer::BaseGameplay
    );
    const FGameInputBlueprintHandle ManualSuspend = InputSub->SuspendLayersUpToForOwner(
        TestWorld.GetGameInstance(),
        EGameInputContextLayer::BaseGameplay
    );
    const FGameInputBlueprintHandle ManualMode = InputSub->AcquireInputModeForOwner(
        TestWorld.GetGameInstance(),
        UGameInputBlueprintLibrary::MakeGameOnlyModeDesc(10, TEXT("Manual"))
    );
    TestTrue(TEXT("显式释放蓝图上下文成功"), InputSub->ReleaseContextHandle(ManualCtx));
    TestFalse(TEXT("重复释放无效蓝图上下文返回 false"), InputSub->ReleaseContextHandle(FGameInputBlueprintHandle()));
    TestTrue(TEXT("显式释放蓝图屏蔽成功"), InputSub->ReleaseLayerSuspendHandle(ManualSuspend));
    TestFalse(TEXT("重复释放无效蓝图屏蔽返回 false"), InputSub->ReleaseLayerSuspendHandle(FGameInputBlueprintHandle()));
    TestTrue(TEXT("显式释放蓝图模式成功"), InputSub->ReleaseInputModeHandle(ManualMode));
    TestFalse(TEXT("重复释放无效蓝图模式返回 false"), InputSub->ReleaseInputModeHandle(FGameInputBlueprintHandle()));

    FGameInputModeState BaseMenuState = FGameInputModeDesc::GameAndUI(0, TEXT("BaseMenu")).State;
    InputSub->SetBaseInputMode(BaseMenuState);
    TestEqual(TEXT("SetBaseInputMode 生效"), InputSub->GetCurrentModeState().Mode, EGameInputMode::GameAndUI);
    InputSub->SetBaseInputMode(FGameInputModeDesc::GameOnly().State);

    FInputContextToken ReplayToken = InputSub->AcquireContext(ContextA, EGameInputContextLayer::CombatOverride, 10, TEXT("Replay"));
    FInputModeToken ReplayMode = InputSub->AcquireInputMode(UGameInputBlueprintLibrary::MakeUIOnlyModeDesc(400, TEXT("ReplayUI")));
    FInputModeToken ReplayModeMoveCtor = MoveTemp(ReplayMode);
    TestTrue(TEXT("模式令牌移动构造有效"), ReplayModeMoveCtor.IsValid());
    FInputModeToken MovedMode = InputSub->AcquireInputMode(FGameInputModeDesc::GameOnly(10, TEXT("Tmp")));
    MovedMode = MoveTemp(ReplayModeMoveCtor);
    TestTrue(TEXT("模式令牌移动赋值有效"), MovedMode.IsValid());
    TestTrue(TEXT("模式令牌 operator bool 为 true"), static_cast<bool>(MovedMode));
    TestTrue(TEXT("模式令牌 GetHandle 有效"), MovedMode.GetHandle().IsValid());
    TestTrue(TEXT("移动后源模式令牌已释放"), ReplayModeMoveCtor.IsReleased());

    InputSub->PlayerControllerChanged(nullptr);
    InputSub->PlayerControllerChanged(FirstPC);
    TestTrue(TEXT("ReplayToEngine 返回成功"), InputSub->ReplayToEngine().IsSuccess());
    TestEqual(TEXT("PC 重建重放后 UIOnly 模式保持"), InputSub->GetCurrentModeState().Mode, EGameInputMode::UIOnly);
    TestEqual(TEXT("PC 重建重放后 ContextA 保持"), InputSub->BuildDebugSnapshot().ActiveContexts.Num(), 1);

    InputSub->ForceResetAllTransientStates();
    TestFalse(TEXT("ForceReset 后旧 ReplayToken 失效"), ReplayToken.IsValid());
    TestFalse(TEXT("ForceReset 后旧 MovedMode 失效"), MovedMode.IsValid());
    TestEqual(TEXT("ForceReset 后模式回落 GameOnly"), InputSub->GetCurrentModeState().Mode, EGameInputMode::GameOnly);

    FInputContextToken KeepUntilShutdown = InputSub->AcquireContext(ContextA, EGameInputContextLayer::BaseGameplay, 0, TEXT("Shutdown"));
    TestTrue(TEXT("Shutdown 前租约有效"), KeepUntilShutdown.IsValid());
    TestWorld.ShutdownNow();
    TestFalse(TEXT("GameInstance Shutdown 后令牌自动失效"), KeepUntilShutdown.IsValid());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputModeDriversAndSplitScreenTest,
    "Game.Input.System.ModeDriversAndSplitScreen",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 PlayerController / EnhancedInputTags / External 三种模式驱动与分屏 Player 0 光标约束
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputModeDriversAndSplitScreenTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FScopedTestInputWorld TestWorld(FName(TEXT("GameInputModeDriversWorld")), true);
    TestTrue(TEXT("测试世界初始化成功"), TestWorld.IsValid());
    if (!TestWorld.IsValid()) {
        return false;
    }

    UGameInputSubsystem* Player0Sub = TestWorld.GetInputSubsystem(0);
    APlayerController* Player0PC = TestWorld.GetPlayerController(0);
    UGameInputTestReceiver* Receiver = NewObject<UGameInputTestReceiver>(TestWorld.GetGameInstance());
    Player0Sub->OnModeStateChanged.AddDynamic(Receiver, &UGameInputTestReceiver::HandleModeStateChanged);

    Player0Sub->SetModeDriverOverride(EGameInputModeDriver::PlayerController);
    {
        FInputModeToken UiToken = Player0Sub->AcquireInputMode(FGameInputModeDesc::UIOnly(400, TEXT("Modal")));
        TestTrue(TEXT("Player 0 开启光标"), Player0PC == nullptr || Player0PC->ShouldShowMouseCursor());
        TestTrue(TEXT("Player 0 忽略移动输入"), Player0PC == nullptr || Player0PC->IsMoveInputIgnored());
        TestEqual(TEXT("收到模式变更委托"), Receiver->ModeChangeCount, 1);

        APlayerController* SecondPC = TestWorld.GetWorld()->SpawnActor<APlayerController>();
        if (SecondPC != nullptr) {
            SecondPC->SetPlayer(TestWorld.GetLocalPlayer(0));
            TestTrue(TEXT("切换新 PC 后仍自动应用忽略移动输入"), SecondPC->IsMoveInputIgnored());
            TestFalse(TEXT("旧 PC 的忽略移动输入计数已被清理"), Player0PC->IsMoveInputIgnored());
        }
    }
    TestTrue(TEXT("退出 UIOnly 后恢复移动输入"), TestWorld.GetPlayerController(0) == nullptr || !TestWorld.GetPlayerController(0)->IsMoveInputIgnored());

    Player0Sub->SetModeDriverOverride(EGameInputModeDriver::External);
    Player0Sub->SetModeDriverOverride(EGameInputModeDriver::External);
    {
        const int32 PrevCount = Receiver->ModeChangeCount;
        FInputModeToken ExternalToken = Player0Sub->AcquireInputMode(FGameInputModeDesc::GameAndUI(300, TEXT("CommonUIBridge")));
        TestEqual(TEXT("External 驱动仍广播仲裁模式状态供外部消费"), Receiver->ModeChangeCount, PrevCount + 1);
    }

    const FGameplayTag ModeMenuTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Mode.Menu")));
    const FGameplayTag ModeModalTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Mode.Modal")));
    Player0Sub->SetModeDriverOverride(EGameInputModeDriver::EnhancedInputTags);
    {
        FGameInputModeDesc TagDesc1 = FGameInputModeDesc::GameOnly(200, TEXT("TagFilter1"));
        TagDesc1.State.ModeTags.AddTag(ModeMenuTag);
        FInputModeToken TagToken1 = Player0Sub->AcquireInputMode(TagDesc1);

        FGameInputModeDesc TagDesc2 = FGameInputModeDesc::UIOnly(300, TEXT("TagFilter2"));
        TagDesc2.State.ModeTags.AddTag(ModeModalTag);
        FInputModeToken TagToken2 = Player0Sub->AcquireInputMode(TagDesc2);
        TestEqual(TEXT("当前驱动为 EnhancedInputTags"), Player0Sub->GetActiveModeDriver(), EGameInputModeDriver::EnhancedInputTags);
        TagToken2.Release();
        TagToken1.Release();
    }
    Player0Sub->SetModeDriverOverride(EGameInputModeDriver::PlayerController);

    APlayerController* DummyNoInputPC = TestWorld.GetWorld()->SpawnActor<APlayerController>();
    if (DummyNoInputPC != nullptr) {
        Player0Sub->PlayerControllerChanged(DummyNoInputPC);
        TestWorld.GetWorld()->GetTimerManager().Tick(0.02f);
        DummyNoInputPC->Destroy();
        Player0Sub->PlayerControllerChanged(TestWorld.GetPlayerController(0));
    }

    ULocalPlayer* Player1 = TestWorld.CreateAdditionalLocalPlayer(1, true);
    TestNotNull(TEXT("成功创建分屏 Player 1"), Player1);
    UGameInputSubsystem* Player1Sub = UGameInputSubsystem::Get(Player1);
    TestNotNull(TEXT("Player 1 拥有独立 UGameInputSubsystem"), Player1Sub);
    if (Player1Sub != nullptr) {
        Player1Sub->SetModeDriverOverride(EGameInputModeDriver::PlayerController);
        FInputModeToken P1UiToken = Player1Sub->AcquireInputMode(FGameInputModeDesc::GameAndUI(300, TEXT("P1Menu")));
        const FGameInputDebugSnapshot P1Snapshot = Player1Sub->BuildDebugSnapshot();
        TestTrue(TEXT("分屏非 Player 0 请求显示光标时被视口约束抑制并记录诊断标记"), P1Snapshot.bSplitScreenCursorSuppressed);
    }

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputDeviceRoutingTest,
    "Game.Input.System.DeviceRouting",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 GameInstance 设备路由子系统的分屏隔离、-nullrhi 安全与 CommonUI 外部注入开关
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputDeviceRoutingTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FScopedTestInputWorld TestWorld(FName(TEXT("GameInputDeviceRoutingWorld")), true);
    TestTrue(TEXT("测试世界初始化成功"), TestWorld.IsValid());
    if (!TestWorld.IsValid()) {
        return false;
    }

    ULocalPlayer* Player1 = TestWorld.CreateAdditionalLocalPlayer(1, false);
    TestNotNull(TEXT("分屏 Player 1 创建成功"), Player1);

    UGameInputDeviceSubsystem* DeviceSub = TestWorld.GetDeviceSubsystem();
    TestNull(TEXT("空对象获取设备子系统返回 nullptr"), UGameInputDeviceSubsystem::Get(nullptr));
    TestEqual(TEXT("从 World 获取设备子系统一致"), UGameInputDeviceSubsystem::Get(TestWorld.GetWorld()), DeviceSub);
    TestTrue(TEXT("非 DedicatedServer 创建设备子系统"), DeviceSub->ShouldCreateSubsystem(TestWorld.GetGameInstance()));
    UGameInputSubsystem* P0Sub = TestWorld.GetInputSubsystem(0);
    UGameInputSubsystem* P1Sub = TestWorld.GetInputSubsystem(1);
    TestNotNull(TEXT("P0/P1 子系统均有效"), P1Sub);

    UGameInputTestReceiver* P0Receiver = NewObject<UGameInputTestReceiver>(TestWorld.GetGameInstance());
    P0Sub->OnInputDeviceChanged.AddDynamic(P0Receiver, &UGameInputTestReceiver::HandleDeviceChanged);

    FGameInputDeviceEvent P0Gamepad;
    P0Gamepad.EventType = EGameInputRawEventType::KeyDown;
    P0Gamepad.SourceDevice = EGameInputDeviceType::Gamepad;
    P0Gamepad.SourceGamepadFamily = EGameGamepadFamily::Xbox;
    P0Gamepad.TimestampSeconds = 1.0;
    P0Gamepad.ReasonName = TEXT("Gamepad_FaceButton_Bottom");

    FGameInputDeviceEvent P1Keyboard;
    P1Keyboard.EventType = EGameInputRawEventType::KeyDown;
    P1Keyboard.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    P1Keyboard.TimestampSeconds = 1.0;
    P1Keyboard.ReasonName = TEXT("SpaceBar");

    TestTrue(TEXT("P0 路由手柄事件触发切换"), DeviceSub->RouteDeviceEventToPlayerIndex(0, P0Gamepad));
    TestTrue(TEXT("P1 路由键鼠事件触发切换"), DeviceSub->RouteDeviceEventToPlayerIndex(1, P1Keyboard));
    TestFalse(TEXT("越界玩家索引安全返回 false"), DeviceSub->RouteDeviceEventToPlayerIndex(99, P1Keyboard));

    TestEqual(TEXT("P0 设备为 Gamepad"), P0Sub->GetActiveDeviceType(), EGameInputDeviceType::Gamepad);
    TestEqual(TEXT("P1 设备为 KeyboardMouse（双人不串）"), P1Sub->GetActiveDeviceType(), EGameInputDeviceType::KeyboardMouse);
    TestEqual(TEXT("P0 收到 1 次设备切换动态委托"), P0Receiver->DeviceChangeCount, 1);

    TestEqual(
        TEXT("预处理器注册状态应与 FSlateApplication 初始化状态一致"),
        DeviceSub->IsDevicePreprocessorRegistered(),
        FSlateApplication::IsInitialized()
    );

    if (FSlateApplication::IsInitialized()) {
        FSlateApplication& SlateApp = FSlateApplication::Get();
        TestTrue(TEXT("启用状态且无外部冲突窗口时 ShouldAcceptSlateEvent 返回 true"), DeviceSub->ShouldAcceptSlateEvent(SlateApp, 0));

        FGameInputPreprocessor TestPreprocessor(DeviceSub);
        const FKeyEvent KeyEv(EKeys::W, FModifierKeysState(), 0u, false, 0u, 0u);
        const FAnalogInputEvent AnalogEv(EKeys::Gamepad_LeftX, FModifierKeysState(), 0u, false, 0u, 0u, 0.8f);
        const FPointerEvent PointerEv(
            0u,
            FVector2D(32.0, 0.0),
            FVector2D::ZeroVector,
            TSet<FKey>(),
            EKeys::LeftMouseButton,
            0.0f,
            FModifierKeysState()
        );
        TestFalse(TEXT("HandleKeyDownEvent 不拦截输入"), TestPreprocessor.HandleKeyDownEvent(SlateApp, KeyEv));
        TestFalse(TEXT("HandleAnalogInputEvent 不拦截输入"), TestPreprocessor.HandleAnalogInputEvent(SlateApp, AnalogEv));
        TestFalse(TEXT("HandleMouseMoveEvent 不拦截输入"), TestPreprocessor.HandleMouseMoveEvent(SlateApp, PointerEv));
        TestFalse(TEXT("HandleMouseButtonDownEvent 不拦截输入"), TestPreprocessor.HandleMouseButtonDownEvent(SlateApp, PointerEv));
        TestFalse(TEXT("HandleMouseWheelOrGestureEvent 不拦截输入"), TestPreprocessor.HandleMouseWheelOrGestureEvent(SlateApp, PointerEv, nullptr));
    }

    DeviceSub->SetDevicePreprocessorEnabled(false);
    DeviceSub->SetDevicePreprocessorEnabled(false);
    TestFalse(TEXT("关闭预处理器后已注销"), DeviceSub->IsDevicePreprocessorRegistered());
    if (FSlateApplication::IsInitialized()) {
        TestFalse(TEXT("停用预处理器后 ShouldAcceptSlateEvent 返回 false"), DeviceSub->ShouldAcceptSlateEvent(FSlateApplication::Get(), 0));
    }
    DeviceSub->SetDevicePreprocessorEnabled(true);
    TestEqual(
        TEXT("重新启用后预处理器状态再次与 FSlateApplication 一致"),
        DeviceSub->IsDevicePreprocessorRegistered(),
        FSlateApplication::IsInitialized()
    );

    TestTrue(
        TEXT("外部 CommonUI 注入状态触发 P0 变更为 PlayStation 手柄"),
        P0Sub->InjectExternalDeviceState(EGameInputDeviceType::Gamepad, EGameGamepadFamily::PlayStation, TEXT("CommonUI"))
    );
    TestEqual(TEXT("P0 更新为 Gamepad"), P0Sub->GetActiveDeviceType(), EGameInputDeviceType::Gamepad);
    TestEqual(TEXT("P0 手柄家族更新为 PlayStation"), P0Sub->GetActiveGamepadFamily(), EGameGamepadFamily::PlayStation);
    return true;
}

#endif
