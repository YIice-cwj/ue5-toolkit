/**
 * @file InputSubsystemIntegrationTest.cpp
 * @brief UGameInputSubsystem 与 UGameInputDeviceSubsystem 生命周期、模式驱动、分屏及 RAII 集成测试
 */

#include "Adapters/FEnhancedInputModeAdapter.h"
#include "Asset/UGameInputConfig.h"
#include "Blueprint/UGameInputBlueprintLibrary.h"
#include "Config/UGameInputSettings.h"
#include "Device/FGameInputPreprocessor.h"
#include "System/FScopedInputBatch.h"
#include "Tests/GameInputTestUtils.h"
#include "Tests/UGameInputTestReceiver.h"

#if WITH_AUTOMATION_TESTS

#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/InputDeviceSubsystem.h"
#include "GameplayTagsManager.h"
#include "GenericPlatform/GenericApplication.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "GenericPlatform/InputDeviceRegistry.h"
#include "Input/Events.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Misc/AutomationTest.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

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
        TEXT("GetFromController 解析一致"),
        UGameInputSubsystem::GetFromController(FirstPC),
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

        FInputContextToken ReprioritizeToken = InputSub->AcquireContext(ContextA, EGameInputContextLayer::CombatOverride, 5, TEXT("Reprioritize"));
        TestEqual(TEXT("无屏障时同 IMC 提升优先级至 205"), InputSub->BuildDebugSnapshot().ActiveContexts[0].EffectivePriority, 205);
        ReprioritizeToken.Release();
        TestEqual(TEXT("释放高优先级租约后同 IMC 降级回 0"), InputSub->BuildDebugSnapshot().ActiveContexts[0].EffectivePriority, 0);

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
        TestEqual(TEXT("优先级提升时 EffectivePriority 更新为 410"), InputSub->BuildDebugSnapshot().ActiveContexts[0].EffectivePriority, 410);
        TokenHighPriority.Release();
        TestEqual(TEXT("释放高优先级租约后 EffectivePriority 回落至 0"), InputSub->BuildDebugSnapshot().ActiveContexts[0].EffectivePriority, 0);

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

    TestFalse(TEXT("未标注 HandleKind 的非零句柄 ReleaseBlueprintHandle 返回 false"), InputSub->ReleaseBlueprintHandle(FGameInputBlueprintHandle::FromPacked(1, EGameInputHandleKind::None)));
    TestFalse(
        TEXT("非法枚举值 HandleKind 的 ReleaseBlueprintHandle 返回 false"),
        InputSub->ReleaseBlueprintHandle(FGameInputBlueprintHandle::FromPacked(1, static_cast<EGameInputHandleKind>(99)))
    );
    TestEqual(
        TEXT("UGameInputSettings::GetCategoryName 返回 Game"),
        GetDefault<UGameInputSettings>()->GetCategoryName(),
        FName(TEXT("Game"))
    );
    TestEqual(
        TEXT("MakeCinematicModeDesc 构造过场屏蔽模式"),
        UGameInputBlueprintLibrary::MakeCinematicModeDesc(450, TEXT("Cinematic")).Priority,
        450
    );
    InputSub->EndInputBatch();
    {
        FScopedInputBatch NullBatch(nullptr);
    }

    UObject* LiveOwner = NewObject<UGameInputTestReceiver>(TestWorld.GetGameInstance());
    const FGameInputBlueprintHandle LiveCtxHandle = InputSub->AcquireContextForOwner(
        LiveOwner,
        ContextA,
        EGameInputContextLayer::BaseGameplay,
        0,
        TEXT("LiveCtx")
    );
    const FGameInputBlueprintHandle LiveSuspendHandle = InputSub->SuspendLayersUpToForOwner(
        LiveOwner,
        EGameInputContextLayer::BaseGameplay
    );
    const FGameInputBlueprintHandle LiveModeHandle = InputSub->AcquireInputModeForOwner(
        LiveOwner,
        UGameInputBlueprintLibrary::MakeGameOnlyModeDesc(10, TEXT("LiveMode"))
    );

    EphemeralOwner->MarkAsGarbage();
    const FGameInputDebugSnapshot PreGcSnapshot = InputSub->BuildDebugSnapshot();
    TestEqual(TEXT("BuildDebugSnapshot 只读统计过期蓝图宿主租约数为 3 且未产生副作用"), PreGcSnapshot.ExpiredOwnerLeaseCount, 3);
    FCoreUObjectDelegates::GetPostGarbageCollect().Broadcast();
    TestEqual(TEXT("PostGarbageCollect 自动回收 3 份失效宿主租约"), InputSub->BuildDebugSnapshot().ExpiredOwnerLeaseCount, 0);
    TestEqual(TEXT("存活宿主租约未受 GC 回收影响"), InputSub->BuildDebugSnapshot().ActiveContexts.Num(), 1);
    TestEqual(TEXT("GC 自动回收后重复调用 CleanupExpiredOwnerLeases 返回 0"), InputSub->CleanupExpiredOwnerLeases(), 0);
    TestTrue(TEXT("显式释放存活上下文租约"), InputSub->ReleaseBlueprintHandle(LiveCtxHandle));
    TestTrue(TEXT("显式释放存活层屏蔽租约"), InputSub->ReleaseBlueprintHandle(LiveSuspendHandle));
    TestTrue(TEXT("显式释放存活模式租约"), InputSub->ReleaseBlueprintHandle(LiveModeHandle));
    TestEqual(TEXT("释放全部存活租约后模式回落到 GameOnly"), InputSub->GetCurrentModeState().Mode, EGameInputMode::GameOnly);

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
        UGameInputBlueprintLibrary::MakeGameOnlyModeDesc(10)
    );
    TestTrue(TEXT("统一 ReleaseBlueprintHandle 释放上下文成功"), InputSub->ReleaseBlueprintHandle(ManualCtx));
    TestFalse(TEXT("重复释放同一上下文句柄返回 false"), InputSub->ReleaseBlueprintHandle(ManualCtx));
    TestFalse(TEXT("释放空蓝图句柄返回 false"), InputSub->ReleaseBlueprintHandle(FGameInputBlueprintHandle()));
    TestTrue(TEXT("统一 ReleaseBlueprintHandle 释放层屏蔽成功"), InputSub->ReleaseBlueprintHandle(ManualSuspend));
    TestTrue(TEXT("统一 ReleaseBlueprintHandle 释放模式成功"), InputSub->ReleaseBlueprintHandle(ManualMode));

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
    TestTrue(
        TEXT("ForceReset 后 PlayerController 光标与忽略移动输入同步复位"),
        FirstPC == nullptr || (!FirstPC->ShouldShowMouseCursor() && !FirstPC->IsMoveInputIgnored())
    );
    {
        FInputModeToken PostResetMode = InputSub->AcquireInputMode(FGameInputModeDesc::UIOnly(400, TEXT("PostReset")));
        TestTrue(TEXT("ForceReset 后适配器依然存活，后续 AcquireInputMode 正常生效"), PostResetMode.IsValid());
        TestTrue(
            TEXT("ForceReset 后新申请 UIOnly 正确驱动光标与忽略移动"),
            FirstPC == nullptr || (FirstPC->ShouldShowMouseCursor() && FirstPC->IsMoveInputIgnored())
        );
    }

    {
        UInputMappingContext* EphemeralContext = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());
        FInputContextToken EphemeralToken = InputSub->AcquireContext(EphemeralContext, EGameInputContextLayer::BaseGameplay, 0, TEXT("SlotReuse"));
        TestTrue(TEXT("临时上下文申请成功"), EphemeralToken.IsValid());
        EphemeralToken.Release();
        UInputMappingContext* ReusedSlotContext = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());
        FInputContextToken ReusedSlotToken = InputSub->AcquireContext(ReusedSlotContext, EGameInputContextLayer::BaseGameplay, 0, TEXT("SlotReuse2"));
        TestTrue(TEXT("释放后的 ContextAssetTable 槽位可正常复用"), ReusedSlotToken.IsValid());
    }

    {
        UInputMappingContext* CountTrackedIMC = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());
        if (FByteProperty* RegProp = FindFProperty<FByteProperty>(UInputMappingContext::StaticClass(), TEXT("RegistrationTrackingMode"))) {
            RegProp->SetPropertyValue_InContainer(
                CountTrackedIMC,
                static_cast<uint8>(EMappingContextRegistrationTrackingMode::CountRegistrations)
            );
        }
        UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub =
            TestWorld.GetLocalPlayer(0)->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
        FInputContextToken CountToken = InputSub->AcquireContext(CountTrackedIMC, EGameInputContextLayer::CombatOverride, 0, TEXT("CountTracked"));
        TestTrue(TEXT("CountRegistrations 上下文成功挂载"), EnhancedInputSub->HasMappingContext(CountTrackedIMC));
        TestTrue(TEXT("首次 ReplayToEngine 成功"), InputSub->ReplayToEngine().IsSuccess());
        TestTrue(TEXT("二次 ReplayToEngine 成功"), InputSub->ReplayToEngine().IsSuccess());
        CountToken.Release();
        TestFalse(TEXT("多次 ReplayToEngine 后释放 Token 仍能彻底卸除 CountRegistrations 上下文"), EnhancedInputSub->HasMappingContext(CountTrackedIMC));
    }

    {
        UInputAction* MappedAction = NewObject<UInputAction>(TestWorld.GetGameInstance());
        UInputMappingContext* KeyQueryIMC = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());
        KeyQueryIMC->MapKey(MappedAction, EKeys::SpaceBar);
        KeyQueryIMC->MapKey(MappedAction, EKeys::Gamepad_FaceButton_Bottom);
        KeyQueryIMC->MapKey(MappedAction, EKeys::TouchKeys[0]);

        const FGameplayTag QueryTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Query.Jump")));
        UGameInputConfig* QueryConfig = NewObject<UGameInputConfig>(TestWorld.GetGameInstance());
        FGameInputActionBindingEntry QueryEntry;
        QueryEntry.InputAction = MappedAction;
        QueryEntry.ActionTag = QueryTag;
        QueryConfig->ActionEntries.Add(QueryEntry);

        FInputContextToken KeyQueryToken = InputSub->AcquireContext(KeyQueryIMC, EGameInputContextLayer::BaseGameplay, 0, TEXT("KeyQuery"));
        if (UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub =
            TestWorld.GetLocalPlayer(0)->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>()) {
            FModifyContextOptions ForceRebuildOptions;
            ForceRebuildOptions.bForceImmediately = true;
            EnhancedInputSub->RequestRebuildControlMappings(ForceRebuildOptions);
        }
        TestEqual(TEXT("空 Action QueryKeysForAction 返回空数组"), InputSub->QueryKeysForAction(nullptr).Num(), 0);
        TestFalse(TEXT("空 Config QueryPrimaryKeyForTag 返回无效键"), InputSub->QueryPrimaryKeyForTag(nullptr, QueryTag).IsValid());
        TestEqual(TEXT("Unknown 设备下过滤模式返回全部 3 个映射按键"), InputSub->QueryKeysForAction(MappedAction, true).Num(), 3);

        InputSub->InjectExternalDeviceState(EGameInputDeviceType::KeyboardMouse, EGameGamepadFamily::None, TEXT("KeyQueryKBM"));
        TestEqual(TEXT("键鼠模式下 QueryPrimaryKeyForAction 返回 SpaceBar"), InputSub->QueryPrimaryKeyForAction(MappedAction), EKeys::SpaceBar);
        TestEqual(TEXT("键鼠模式下过滤后仅保留 1 个键鼠按键"), InputSub->QueryKeysForAction(MappedAction, true).Num(), 1);
        TestEqual(TEXT("未过滤模式下返回全部 3 个映射按键"), InputSub->QueryKeysForAction(MappedAction, false).Num(), 3);

        InputSub->InjectExternalDeviceState(EGameInputDeviceType::Touch, EGameGamepadFamily::None, TEXT("KeyQueryTouch"));
        TestEqual(TEXT("触控模式下 QueryPrimaryKeyForAction 返回 TouchKeys[0]"), InputSub->QueryPrimaryKeyForAction(MappedAction), EKeys::TouchKeys[0]);

        InputSub->InjectExternalDeviceState(EGameInputDeviceType::Gamepad, EGameGamepadFamily::Xbox, TEXT("KeyQueryPad"));
        TestEqual(
            TEXT("手柄模式下 QueryPrimaryKeyForTag 返回 Gamepad_FaceButton_Bottom"),
            InputSub->QueryPrimaryKeyForTag(QueryConfig, QueryTag),
            EKeys::Gamepad_FaceButton_Bottom
        );
    }

    FInputContextToken KeepUntilShutdown = InputSub->AcquireContext(ContextA, EGameInputContextLayer::BaseGameplay, 0, TEXT("Shutdown"));
    FInputLayerSuspendToken KeepSuspendUntilShutdown = InputSub->SuspendLayersUpTo(EGameInputContextLayer::BaseGameplay);
    FInputModeToken KeepModeUntilShutdown = InputSub->AcquireInputMode(FGameInputModeDesc::UIOnly(400, TEXT("ShutdownMode")));
    TestTrue(TEXT("Shutdown 前三类令牌均有效"), KeepUntilShutdown.IsValid() && KeepSuspendUntilShutdown.IsValid() && KeepModeUntilShutdown.IsValid());
    TestWorld.ShutdownNow();
    TestFalse(TEXT("GameInstance Shutdown 后上下文令牌自动失效"), KeepUntilShutdown.IsValid());
    TestFalse(TEXT("GameInstance Shutdown 后层屏蔽令牌自动失效"), KeepSuspendUntilShutdown.IsValid());
    TestFalse(TEXT("GameInstance Shutdown 后模式令牌自动失效"), KeepModeUntilShutdown.IsValid());
    KeepUntilShutdown.Release();
    KeepSuspendUntilShutdown.Release();
    KeepModeUntilShutdown.Release();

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
        UInputMappingContext* BatchIMC1 = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());
        UInputMappingContext* BatchIMC2 = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());
        const int32 PreBatchModeCount = Receiver->ModeChangeCount;
        FInputContextToken BatchCtx1;
        FInputContextToken BatchCtx2;
        FInputModeToken BatchMode;
        {
            FScopedInputBatch OuterBatch(Player0Sub);
            FScopedInputBatch InnerBatch(Player0Sub);
            BatchCtx1 = Player0Sub->AcquireContext(BatchIMC1, EGameInputContextLayer::BaseGameplay, 0, TEXT("Batch1"));
            BatchCtx2 = Player0Sub->AcquireContext(BatchIMC2, EGameInputContextLayer::CombatOverride, 0, TEXT("Batch2"));
            BatchMode = Player0Sub->AcquireInputMode(FGameInputModeDesc::GameAndUI(250, TEXT("BatchIntermediate")));
            FInputModeToken BatchOverrideMode = Player0Sub->AcquireInputMode(FGameInputModeDesc::UIOnly(350, TEXT("BatchFinal")));
            TestEqual(TEXT("批处理作用域未退出前不广播模式变更"), Receiver->ModeChangeCount, PreBatchModeCount);
            BatchMode = MoveTemp(BatchOverrideMode);
            TestEqual(TEXT("嵌套批处理仍暂缓模式广播"), Receiver->ModeChangeCount, PreBatchModeCount);
        }
        TestEqual(TEXT("退出最外层批处理后合并为 1 次模式变更广播"), Receiver->ModeChangeCount, PreBatchModeCount + 1);
        TestEqual(TEXT("批处理最终生效模式为 UIOnly"), Player0Sub->GetCurrentModeState().Mode, EGameInputMode::UIOnly);
        TestEqual(TEXT("批处理同步了 2 个上下文"), Player0Sub->BuildDebugSnapshot().ActiveContexts.Num(), 2);
    }
    Receiver->ModeChangeCount = 0;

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

    {
        APlayerController* ActivePC = TestWorld.GetPlayerController(0);
        FInputModeToken BaseUiToken = Player0Sub->AcquireInputMode(FGameInputModeDesc::GameAndUI(300, TEXT("MoveEdgeBase")));
        TestTrue(TEXT("基础 GameAndUI 不忽略移动输入"), ActivePC == nullptr || !ActivePC->IsMoveInputIgnored());

        FGameInputModeDesc IgnoreMoveDesc = FGameInputModeDesc::GameAndUI(350, TEXT("MoveEdgeLock"));
        IgnoreMoveDesc.State.bIgnoreMoveInput = true;
        FInputModeToken IgnoreMoveToken = Player0Sub->AcquireInputMode(IgnoreMoveDesc);
        TestTrue(TEXT("仅变更 bIgnoreMoveInput 时正确生效"), ActivePC == nullptr || ActivePC->IsMoveInputIgnored());

        if (ActivePC != nullptr) {
            TestWorld.GetLocalPlayer(0)->PlayerController = nullptr;
            Player0Sub->PlayerControllerChanged(nullptr);
            TestFalse(TEXT("控制器置空时 FPlayerControllerModeAdapter::Apply(nullptr) 自动清理旧 PC 的忽略移动计数"), ActivePC->IsMoveInputIgnored());
            TestWorld.GetLocalPlayer(0)->PlayerController = ActivePC;
            Player0Sub->PlayerControllerChanged(ActivePC);
            TestTrue(TEXT("控制器恢复后重新应用忽略移动"), ActivePC->IsMoveInputIgnored());
        }

        IgnoreMoveToken.Release();
        TestTrue(TEXT("释放后恢复移动输入"), ActivePC == nullptr || !ActivePC->IsMoveInputIgnored());
    }

    {
        FEnhancedInputModeAdapter NullAdapter;
        NullAdapter.Apply(nullptr, FGameInputModeDesc::UIOnly().State);
        NullAdapter.Reset(nullptr);
    }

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

        APlayerController* TagSwitchedPC = TestWorld.GetWorld()->SpawnActor<APlayerController>();
        if (TagSwitchedPC != nullptr) {
            TagSwitchedPC->SetPlayer(TestWorld.GetLocalPlayer(0));
            const UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub =
                TestWorld.GetLocalPlayer(0)->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
            const UEnhancedPlayerInput* PlayerInput = EnhancedInputSub != nullptr ? EnhancedInputSub->GetPlayerInput() : nullptr;
            TestTrue(
                TEXT("EnhancedInputTags 驱动下切换 PlayerController 重放后 ModeTags 未丢失"),
                PlayerInput == nullptr || PlayerInput->GetCurrentInputMode().HasTagExact(ModeMenuTag)
            );
        }

        TagToken1.Release();
    }

    {
        APlayerController* OriginalEnhancedPC = TestWorld.GetPlayerController(0);
        APlayerController* NullInputEnhancedPC = TestWorld.GetWorld()->SpawnActor<APlayerController>();
        if (OriginalEnhancedPC != nullptr && NullInputEnhancedPC != nullptr) {
            TestWorld.GetLocalPlayer(0)->PlayerController = NullInputEnhancedPC;
            Player0Sub->PlayerControllerChanged(NullInputEnhancedPC);

            FGameInputModeDesc DeferredTagDesc = FGameInputModeDesc::GameOnly(320, TEXT("DeferredEnhancedTag"));
            DeferredTagDesc.State.ModeTags.AddTag(ModeMenuTag);
            FInputModeToken DeferredTagToken = Player0Sub->AcquireInputMode(DeferredTagDesc);
            TestTrue(TEXT("PlayerInput 为空时带 ModeTags 的 ReplayToEngine 返回 Failure"), Player0Sub->ReplayToEngine().IsFailure());

            TestWorld.GetLocalPlayer(0)->PlayerController = OriginalEnhancedPC;
            TestWorld.GetWorld()->GetTimerManager().Tick(0.02f);
            const UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub =
                TestWorld.GetLocalPlayer(0)->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
            const UEnhancedPlayerInput* PlayerInput = EnhancedInputSub != nullptr ? EnhancedInputSub->GetPlayerInput() : nullptr;
            TestTrue(
                TEXT("恢复 PlayerInput 后延迟重放自动下发 ModeTags 且未丢失"),
                PlayerInput == nullptr || PlayerInput->GetCurrentInputMode().HasTagExact(ModeMenuTag)
            );
            DeferredTagToken.Release();
        }
        if (NullInputEnhancedPC != nullptr) {
            NullInputEnhancedPC->Destroy();
        }
    }
    Player0Sub->SetModeDriverOverride(EGameInputModeDriver::PlayerController);

    APlayerController* DummyNoInputPC = TestWorld.GetWorld()->SpawnActor<APlayerController>();
    if (DummyNoInputPC != nullptr) {
        APlayerController* OriginalPC = TestWorld.GetPlayerController(0);
        UInputMappingContext* DeferredIMC = NewObject<UInputMappingContext>(TestWorld.GetGameInstance());
        FInputContextToken DeferredToken = Player0Sub->AcquireContext(DeferredIMC, EGameInputContextLayer::BaseGameplay, 0, TEXT("Deferred"));
        TestWorld.GetLocalPlayer(0)->PlayerController = DummyNoInputPC;
        Player0Sub->PlayerControllerChanged(DummyNoInputPC);
        TestTrue(TEXT("无 PlayerInput 时 ReplayToEngine 返回 Failure 而非假成功"), Player0Sub->ReplayToEngine().IsFailure());
        Player0Sub->ForceResetAllTransientStates();
        TestTrue(TEXT("ForceResetAllTransientStates 清理挂起定时器后可恢复调度"), !DeferredToken.IsValid());

        FInputContextToken PostTimerToken = Player0Sub->AcquireContext(DeferredIMC, EGameInputContextLayer::BaseGameplay, 0, TEXT("PostTimer"));
        Player0Sub->PlayerControllerChanged(DummyNoInputPC);
        {
            FInputContextToken ExtraDeferredToken = Player0Sub->AcquireContext(DeferredIMC, EGameInputContextLayer::CombatOverride, 0, TEXT("PostTimer2"));
            TestWorld.GetLocalPlayer(0)->PlayerController = OriginalPC;
            TestWorld.GetWorld()->GetTimerManager().Tick(0.02f);
        }
        DummyNoInputPC->Destroy();
        Player0Sub->PlayerControllerChanged(OriginalPC);
        TestEqual(TEXT("切回有效控制器后延迟重放与上下文恢复正常"), Player0Sub->BuildDebugSnapshot().ActiveContexts.Num(), 1);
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
        FInputModeToken P1NoCursorToken = Player1Sub->AcquireInputMode(FGameInputModeDesc::GameOnly(350, TEXT("P1Game")));
        TestFalse(TEXT("分屏非 Player 0 不请求显示光标时不标记抑制"), Player1Sub->BuildDebugSnapshot().bSplitScreenCursorSuppressed);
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
        TestEqual(
            TEXT("预处理器 GetDebugName 返回固定调试标识"),
            FString(TestPreprocessor.GetDebugName()),
            FString(TEXT("GameInputDevicePreprocessor"))
        );
        if (SlateApp.GetPlatformApplication().IsValid() && SlateApp.GetPlatformApplication()->Cursor.IsValid()) {
            TestPreprocessor.Tick(0.016f, SlateApp, SlateApp.GetPlatformApplication()->Cursor.ToSharedRef());
        }
        const FKeyEvent KeyEv(EKeys::W, FModifierKeysState(), 0u, false, 0u, 0u);
        const FKeyEvent RepeatKeyEv(EKeys::W, FModifierKeysState(), 0u, true, 0u, 0u);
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
        TestFalse(TEXT("HandleKeyDownEvent 自动忽略重复按键"), TestPreprocessor.HandleKeyDownEvent(SlateApp, RepeatKeyEv));
        TestFalse(TEXT("HandleAnalogInputEvent 不拦截输入"), TestPreprocessor.HandleAnalogInputEvent(SlateApp, AnalogEv));
        TestFalse(TEXT("HandleMouseMoveEvent 不拦截输入"), TestPreprocessor.HandleMouseMoveEvent(SlateApp, PointerEv));
        TestFalse(TEXT("HandleMouseButtonDownEvent 不拦截输入"), TestPreprocessor.HandleMouseButtonDownEvent(SlateApp, PointerEv));
        TestFalse(TEXT("HandleMouseWheelOrGestureEvent 不拦截输入"), TestPreprocessor.HandleMouseWheelOrGestureEvent(SlateApp, PointerEv, nullptr));
    }

    TestFalse(
        TEXT("非活跃顶层窗口拦截 Slate 事件"),
        UGameInputDeviceSubsystem::EvaluateViewportEligibility(false, true, true, true, true, true, false)
    );
    TestFalse(
        TEXT("非本实例焦点窗口拦截 Slate 事件"),
        UGameInputDeviceSubsystem::EvaluateViewportEligibility(true, false, true, true, true, true, false)
    );
    TestTrue(
        TEXT("无 GameViewportWidget 时回退放行"),
        UGameInputDeviceSubsystem::EvaluateViewportEligibility(true, true, false, false, false, false, true)
    );
    TestFalse(
        TEXT("PIE 下鼠标移出视口且无捕获时拦截 MouseMove"),
        UGameInputDeviceSubsystem::EvaluateViewportEligibility(true, true, true, false, true, false, true)
    );
    TestTrue(
        TEXT("PIE 下鼠标在视口内捕获时放行 MouseMove"),
        UGameInputDeviceSubsystem::EvaluateViewportEligibility(true, true, true, false, false, true, true)
    );
    TestTrue(
        TEXT("PIE 下鼠标在视口内捕获时放行非 MouseMove 事件"),
        UGameInputDeviceSubsystem::EvaluateViewportEligibility(true, true, true, false, false, true, false)
    );
    TestFalse(
        TEXT("PIE 下编辑器面板持有焦点且未悬停视口时拦截按键"),
        UGameInputDeviceSubsystem::EvaluateViewportEligibility(true, true, true, false, false, false, false)
    );
    TestTrue(
        TEXT("PIE 下视口聚焦时放行按键"),
        UGameInputDeviceSubsystem::EvaluateViewportEligibility(true, true, true, false, true, false, false)
    );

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

    if (UInputDeviceSubsystem::Get() != nullptr) {
        const FInputDeviceId DefaultDeviceId = IPlatformInputDeviceMapper::Get().GetDefaultInputDevice();
        if (DefaultDeviceId.IsValid()) {
            const TOptional<FInputDeviceDescriptor> PreviousDescriptor = FInputDeviceRegistry::FindDescriptor(DefaultDeviceId);

            P0Sub->InjectExternalDeviceState(EGameInputDeviceType::KeyboardMouse, EGameGamepadFamily::None, TEXT("PreHwTest"));
            FInputDeviceDescriptor XboxDescriptor;
            XboxDescriptor.HardwareDeviceHandle = DefaultDeviceId;
            XboxDescriptor.InputDeviceName = TEXT("TestInput");
            XboxDescriptor.HardwareDeviceIdentifier = TEXT("Gamepad_Xbox");
            FInputDeviceRegistry::RegisterDevice(XboxDescriptor);
            FGameInputDeviceEvent GenericGamepadEv;
            GenericGamepadEv.EventType = EGameInputRawEventType::KeyDown;
            GenericGamepadEv.SourceDevice = EGameInputDeviceType::Gamepad;
            GenericGamepadEv.SourceGamepadFamily = EGameGamepadFamily::None;
            GenericGamepadEv.TimestampSeconds = FPlatformTime::Seconds() + 1.0;
            GenericGamepadEv.ReasonName = TEXT("Gamepad_FaceButton_Bottom");
            TestTrue(
                TEXT("按 SlateUserIndex 路由无厂商手柄事件时从 HardwareDeviceIdentifier 自动解析 Xbox 家族"),
                DeviceSub->RouteDeviceEventBySlateUserIndex(0, GenericGamepadEv)
            );
            TestEqual(TEXT("HardwareDeviceIdentifier 解析为 Xbox"), P0Sub->GetActiveGamepadFamily(), EGameGamepadFamily::Xbox);

            P0Sub->InjectExternalDeviceState(EGameInputDeviceType::KeyboardMouse, EGameGamepadFamily::None, TEXT("PreClassFallback"));
            FInputDeviceDescriptor PsDescriptor;
            PsDescriptor.HardwareDeviceHandle = DefaultDeviceId;
            PsDescriptor.InputDeviceName = TEXT("DualSenseController");
            PsDescriptor.HardwareDeviceIdentifier = TEXT("Generic");
            FInputDeviceRegistry::RegisterDevice(PsDescriptor);
            GenericGamepadEv.TimestampSeconds = FPlatformTime::Seconds() + 2.0;
            TestTrue(
                TEXT("HardwareDeviceIdentifier 未指定厂商时回落 InputClassName 解析 PlayStation 家族"),
                DeviceSub->RouteDeviceEventBySlateUserIndex(0, GenericGamepadEv)
            );
            TestEqual(TEXT("InputClassName 解析为 PlayStation"), P0Sub->GetActiveGamepadFamily(), EGameGamepadFamily::PlayStation);

            if (PreviousDescriptor.IsSet()) {
                FInputDeviceRegistry::RegisterDevice(PreviousDescriptor.GetValue());
            } else {
                FInputDeviceRegistry::RemoveDevice(DefaultDeviceId);
            }
        }
    }
    TestFalse(
        TEXT("不存在的 SlateUserIndex 路由安全返回 false"),
        DeviceSub->RouteDeviceEventBySlateUserIndex(99, P1Keyboard)
    );
    return true;
}

#endif
