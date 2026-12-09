/**
 * @file InputBinderComponentTest.cpp
 * @brief UGameInputConfig、UGameInputBinderComponent 与 UGameInputBindingLibrary 自动化测试
 */

#include "Asset/UGameInputConfig.h"
#include "Binding/UGameInputBinderComponent.h"
#include "Binding/UGameInputBindingLibrary.h"
#include "Tests/GameInputTestUtils.h"
#include "Tests/UGameInputTestReceiver.h"

#if WITH_AUTOMATION_TESTS

#include "EnhancedInputComponent.h"
#include "GameFramework/Actor.h"
#include "GameFramework/WorldSettings.h"
#include "GameplayTagsManager.h"
#include "InputAction.h"
#include "Misc/AutomationTest.h"

using Game::Input::Test::FScopedTestInputWorld;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputConfigAndBinderTest,
    "Game.Input.Binding.ConfigAndBinder",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证配置校验、组合式绑定句柄去重防重、静态函数库解绑与 UnPossess 缓冲清理
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputConfigAndBinderTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FScopedTestInputWorld TestWorld(FName(TEXT("GameInputBinderWorld")), false);
    TestTrue(TEXT("测试世界初始化成功"), TestWorld.IsValid());
    if (!TestWorld.IsValid()) {
        return false;
    }

    const FGameplayTag DodgeTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Bind.Dodge")));
    const FGameplayTag AttackTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Bind.Attack")));
    const FGameplayTag MissingTag = UGameplayTagsManager::Get().AddNativeGameplayTag(FName(TEXT("Input.Test.Bind.Missing")));

    UInputAction* DodgeAction = NewObject<UInputAction>(TestWorld.GetGameInstance());
    UInputAction* AttackAction = NewObject<UInputAction>(TestWorld.GetGameInstance());

    UGameInputConfig* Config = NewObject<UGameInputConfig>(TestWorld.GetGameInstance());
    FGameInputActionBindingEntry EntryDodge;
    EntryDodge.InputAction = DodgeAction;
    EntryDodge.ActionTag = DodgeTag;
    EntryDodge.bAutoBufferOnTrigger = true;
    EntryDodge.AutoBufferTriggerEvent = ETriggerEvent::Started;
    EntryDodge.DefaultBufferWindowSeconds = 0.2f;
    EntryDodge.DefaultBufferPriority = 20;

    FGameInputActionBindingEntry EntryAttack;
    EntryAttack.InputAction = AttackAction;
    EntryAttack.ActionTag = AttackTag;

    Config->ActionEntries.Add(EntryDodge);
    Config->ActionEntries.Add(EntryAttack);

    TArray<FString> ConfigErrors;
    TestTrue(TEXT("合法配置表 ValidateConfig 通过"), Config->ValidateConfig(ConfigErrors));
    TestEqual(TEXT("FindActionByTag 精确命中 DodgeAction"), Config->FindActionByTag(DodgeTag), static_cast<const UInputAction*>(DodgeAction));
    TestNull(TEXT("未配置 Tag 返回 nullptr"), Config->FindActionByTag(MissingTag));

    FGameInputActionBindingEntry FoundEntry;
    TestTrue(TEXT("FindEntryByTag 命中 Dodge"), Config->FindEntryByTag(DodgeTag, FoundEntry));
    TestFalse(TEXT("无效 Tag FindEntryByTag 返回 false"), Config->FindEntryByTag(FGameplayTag(), FoundEntry));
    TestFalse(TEXT("无效 Tag FindActionByTag 返回 nullptr"), Config->FindActionByTag(FGameplayTag()) != nullptr);
    TestFalse(TEXT("未命中 FindEntryByTag 返回 false"), Config->FindEntryByTag(MissingTag, FoundEntry));

    UGameInputConfig* BadConfig = NewObject<UGameInputConfig>(TestWorld.GetGameInstance());
    BadConfig->ActionEntries.Add(EntryDodge);
    FGameInputActionBindingEntry InvalidTagEntry = EntryAttack;
    InvalidTagEntry.ActionTag = FGameplayTag();
    BadConfig->ActionEntries.Add(InvalidTagEntry);
    FGameInputActionBindingEntry DuplicateBad = EntryDodge;
    DuplicateBad.InputAction = nullptr;
    DuplicateBad.DefaultBufferWindowSeconds = 0.0f;
    BadConfig->ActionEntries.Add(DuplicateBad);
    TestFalse(TEXT("含重复 Tag 与空 Action 的配置表 ValidateConfig 失败"), BadConfig->ValidateConfig(ConfigErrors));
    TestTrue(TEXT("错误诊断条数大于等于 4"), ConfigErrors.Num() >= 4);

    TestWorld.GetWorld()->InitializeActorsForPlay(FURL());

    AActor* HostActor = TestWorld.GetWorld()->SpawnActor<AActor>();
    TestNotNull(TEXT("测试宿主 Actor 创建成功"), HostActor);
    UEnhancedInputComponent* EnhancedInputComp = NewObject<UEnhancedInputComponent>(HostActor);
    HostActor->AddInstanceComponent(EnhancedInputComp);
    EnhancedInputComp->RegisterComponent();
    UGameInputBinderComponent* Binder = NewObject<UGameInputBinderComponent>(HostActor);
    HostActor->AddInstanceComponent(Binder);
    Binder->RegisterComponent();
    TestWorld.GetWorld()->GetWorldSettings()->NotifyBeginPlay();

    TestTrue(
        TEXT("空 InputComponent 调用 BindToInputComponent 返回失败"),
        Binder->BindToInputComponent(nullptr, Config).IsFailure()
    );
    TestFalse(TEXT("蓝图入口 BindConfigToInputComponent 对空组件返回 false"), Binder->BindConfigToInputComponent(nullptr, Config));
    TestTrue(
        TEXT("空 Config 调用 BindToInputComponent 返回失败"),
        Binder->BindToInputComponent(EnhancedInputComp, nullptr).IsFailure()
    );

    UGameInputTestReceiver* Receiver = NewObject<UGameInputTestReceiver>(TestWorld.GetGameInstance());
    Binder->OnTagActionEvent.AddDynamic(Receiver, &UGameInputTestReceiver::HandleTagAction);

    const TGameStatusResult<int32> BindRes1 = Binder->BindToInputComponent(EnhancedInputComp, Config);
    TestTrue(TEXT("首次 BindToInputComponent 成功"), BindRes1.IsSuccess());
    TestEqual(TEXT("绑定有效条目数为 2"), BindRes1.GetValue(), 2);
    TestEqual(TEXT("2 个条目共产生 6 个事件句柄"), Binder->GetBoundHandleCount(), 6);
    TestEqual(TEXT("EnhancedInputComponent 上共有 6 条事件绑定"), EnhancedInputComp->GetActionEventBindings().Num(), 6);

    const TGameStatusResult<int32> BindRes2 = Binder->BindToInputComponent(EnhancedInputComp, Config);
    TestTrue(TEXT("二次重绑 BindToInputComponent 成功"), BindRes2.IsSuccess());
    TestEqual(TEXT("重绑前自动移除旧句柄，绑定数不翻倍"), EnhancedInputComp->GetActionEventBindings().Num(), 6);

    const FInputActionInstance DodgeInstance(DodgeAction);
    for (const TUniquePtr<FEnhancedInputActionEventBinding>& Binding : EnhancedInputComp->GetActionEventBindings()) {
        if (Binding && Binding->GetAction() == DodgeAction) {
            Binding->Execute(DodgeInstance);
        }
    }
    TestEqual(TEXT("执行 Dodge 的 Started/Triggered/Completed 共触发 3 次动态委托"), Receiver->TagActionCount, 3);
    TestEqual(TEXT("Started 开启自动入缓冲向队列写入 1 条 Dodge"), Binder->GetBufferQueue().Num(), 1);

    FGameplayTagContainer AllowedDodge;
    AllowedDodge.AddTag(DodgeTag);
    FBufferedInputEntry AutoBufferedEntry;
    TestTrue(TEXT("ConsumeBestBufferedAction 成功消费自动入缓冲的 Dodge"), Binder->ConsumeBestBufferedAction(AllowedDodge, AutoBufferedEntry));
    TestEqual(TEXT("消费条目标签为 DodgeTag"), AutoBufferedEntry.ActionTag, DodgeTag);

    TestTrue(
        TEXT("BindSingleActionByTag 空输入组件返回 Failure"),
        Binder->BindSingleActionByTag(nullptr, Config, DodgeTag, ETriggerEvent::Started).IsFailure()
    );
    TestTrue(
        TEXT("BindSingleActionByTag 空 Config 返回 Failure"),
        Binder->BindSingleActionByTag(EnhancedInputComp, nullptr, DodgeTag, ETriggerEvent::Started).IsFailure()
    );
    const TGameStatusResult<uint32> MissingSingleRes = Binder->BindSingleActionByTag(
        EnhancedInputComp,
        Config,
        MissingTag,
        ETriggerEvent::Started
    );
    TestTrue(TEXT("绑定未登记 Tag 返回 Failure"), MissingSingleRes.IsFailure());

    const TGameStatusResult<uint32> ValidSingleRes = Binder->BindSingleActionByTag(
        EnhancedInputComp,
        Config,
        DodgeTag,
        ETriggerEvent::Canceled
    );
    TestTrue(TEXT("BindSingleActionByTag 成功"), ValidSingleRes.IsSuccess());
    TestEqual(TEXT("追加单项绑定后句柄数增至 7"), EnhancedInputComp->GetActionEventBindings().Num(), 7);
    EnhancedInputComp->GetActionEventBindings().Last()->Execute(DodgeInstance);
    TestEqual(TEXT("执行单项绑定回调使 TagActionCount 增至 4"), Receiver->TagActionCount, 4);

    Binder->GetMutableBufferQueue().SetMaxCapacity(8);
    TestEqual(TEXT("GetMutableBufferQueue 可调整容量"), Binder->GetBufferQueue().GetMaxCapacity(), 8);

    TestTrue(TEXT("手动写入动作缓冲成功"), Binder->BufferAction(DodgeTag, 0.5f, 15, FInputActionValue(true)));
    FBufferedInputEntry ConsumedEntry;
    TestTrue(TEXT("从 Binder 消费精确缓冲成功"), Binder->ConsumeBufferedAction(DodgeTag, ConsumedEntry));
    TestEqual(TEXT("消费条目标签为 DodgeTag"), ConsumedEntry.ActionTag, DodgeTag);

    TestTrue(TEXT("再次写入缓冲用于 UnPossess 清理验证"), Binder->BufferAction(AttackTag, 0.5f, 10, FInputActionValue(true)));
    Binder->HandleUnPossess();
    TestEqual(TEXT("HandleUnPossess 清空全部绑定句柄"), Binder->GetBoundHandleCount(), 0);
    TestEqual(TEXT("HandleUnPossess 同步清理 EnhancedInputComponent"), EnhancedInputComp->GetActionEventBindings().Num(), 0);
    TestEqual(TEXT("HandleUnPossess 清空缓冲队列"), Binder->GetBufferQueue().Num(), 0);

    TArray<uint32> LibHandles;
    uint32 LibHandle = 0u;
    TestTrue(
        TEXT("静态函数库空组件返回 Failure"),
        UGameInputBindingLibrary::BindActionByTag(
            nullptr,
            Config,
            AttackTag,
            ETriggerEvent::Triggered,
            Receiver,
            &UGameInputTestReceiver::HandleNativeAction,
            LibHandle
        ).IsFailure()
    );
    TestTrue(
        TEXT("静态函数库空 Config 返回 Failure"),
        UGameInputBindingLibrary::BindActionByTag(
            EnhancedInputComp,
            nullptr,
            AttackTag,
            ETriggerEvent::Triggered,
            Receiver,
            &UGameInputTestReceiver::HandleNativeAction,
            LibHandle
        ).IsFailure()
    );
    TestTrue(
        TEXT("静态函数库缺失 Tag 返回 Failure"),
        UGameInputBindingLibrary::BindActionByTag(
            EnhancedInputComp,
            Config,
            MissingTag,
            ETriggerEvent::Triggered,
            Receiver,
            &UGameInputTestReceiver::HandleNativeAction,
            LibHandle
        ).IsFailure()
    );
    const TGameStatusResult<void> LibRes = UGameInputBindingLibrary::BindActionByTag(
        EnhancedInputComp,
        Config,
        AttackTag,
        ETriggerEvent::Triggered,
        Receiver,
        &UGameInputTestReceiver::HandleNativeAction,
        LibHandle
    );
    TestTrue(TEXT("静态函数库 BindActionByTag 成功"), LibRes.IsSuccess());
    EnhancedInputComp->GetActionEventBindings().Last()->Execute(FInputActionInstance(AttackAction));
    TestEqual(TEXT("静态函数库绑定的成员回调被触发"), Receiver->NativeActionCount, 1);
    LibHandles.Add(LibHandle);
    TestEqual(TEXT("静态函数库移除 1 个句柄"), UGameInputBindingLibrary::UnbindHandles(EnhancedInputComp, LibHandles), 1);
    TestEqual(TEXT("移除后组件无残留绑定"), EnhancedInputComp->GetActionEventBindings().Num(), 0);

    TestTrue(TEXT("重新绑定后通过 HostActor->Destroy 验证 EndPlay 自动清理"), Binder->BindConfigToInputComponent(EnhancedInputComp, Config));
    HostActor->Destroy();
    TestEqual(TEXT("EndPlay 后绑定句柄已清空"), Binder->GetBoundHandleCount(), 0);
    return true;
}

#endif
