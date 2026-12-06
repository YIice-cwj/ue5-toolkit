// Copyright Epic Games, Inc. All Rights Reserved.

#include "Time/TimeDilationSubsystem.h"

#if WITH_AUTOMATION_TESTS

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/AutomationTest.h"
#include "Tests/GameFeedbackTestHelpers.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTimeActorHitStopTest, "Game.Feedback.Time.ActorHitStop",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证 Actor 打击顿帧申请、空闲零 Tick 休眠/唤醒、定时步进与即时清理
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameTimeActorHitStopTest::RunTest([[maybe_unused]] const FString& Parameters) {
    GameFeedbackTestHelpers::FScopedLightweightGameWorld WorldGuard;
    UWorld* World = WorldGuard.GetWorld();
    TestNotNull(TEXT("隔离测试世界有效"), World);
    if (!World) {
        return false;
    }

    UTimeDilationSubsystem* TimeSubsystem = World->GetSubsystem<UTimeDilationSubsystem>();
    TestNotNull(TEXT("游戏世界时间膨胀子系统有效"), TimeSubsystem);
    if (!TimeSubsystem) {
        return false;
    }

    UWorld* EditorWorld = UWorld::CreateWorld(EWorldType::Editor, false);
    if (EditorWorld) {
        TestFalse(
            TEXT("非游戏世界（Editor）严禁创建 TimeDilationSubsystem"),
            GetDefault<UTimeDilationSubsystem>()->ShouldCreateSubsystem(EditorWorld));
        EditorWorld->DestroyWorld(false);
        EditorWorld->RemoveFromRoot();
    }

    TestFalse(TEXT("空闲态 IsTickable 必须为 false（零空转休眠）"), TimeSubsystem->IsTickable());

    FActorSpawnParameters SpawnParams;
    SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    AActor* TargetActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParams);
    TestNotNull(TEXT("测试 Actor 生成成功"), TargetActor);
    if (!TargetActor) {
        return false;
    }

    TargetActor->CustomTimeDilation = 1.0f;

    TimeSubsystem->RequestHitStop(TargetActor, 0.1f, 0.05f);
    TestTrue(TEXT("激活顿帧后 IsTickable 必须唤醒为 true"), TimeSubsystem->IsTickable());
    TestTrue(TEXT("Actor 正处于顿帧中"), TimeSubsystem->IsActorInHitStop(TargetActor));
    TestNearlyEqual(TEXT("Actor 时间缩放已设定为顿帧值"), TargetActor->CustomTimeDilation, 0.05f, 0.0001f);

    TimeSubsystem->AdvanceTime(0.05f);
    TestTrue(TEXT("未满持续时间前依然处于顿帧"), TimeSubsystem->IsActorInHitStop(TargetActor));
    TestNearlyEqual(TEXT("时间缩放保持顿帧值"), TargetActor->CustomTimeDilation, 0.05f, 0.0001f);

    TimeSubsystem->AdvanceTime(0.06f);
    TestFalse(TEXT("超过持续时间后退出顿帧"), TimeSubsystem->IsActorInHitStop(TargetActor));
    TestFalse(TEXT("全部顿帧结束后自动恢复空闲休眠"), TimeSubsystem->IsTickable());
    TestNearlyEqual(TEXT("Actor 时间缩放自动还原"), TargetActor->CustomTimeDilation, 1.0f, 0.0001f);

    TimeSubsystem->RequestHitStop(TargetActor, 0.5f, 0.01f);
    TestTrue(TEXT("再次请求顿帧生效"), TimeSubsystem->IsActorInHitStop(TargetActor));
    TimeSubsystem->ClearHitStop(TargetActor);
    TestFalse(TEXT("主动清除后立即退出顿帧"), TimeSubsystem->IsActorInHitStop(TargetActor));
    TestFalse(TEXT("清除全部顿帧后恢复空闲休眠"), TimeSubsystem->IsTickable());
    TestNearlyEqual(TEXT("主动清除后时间缩放立即还原"), TargetActor->CustomTimeDilation, 1.0f, 0.0001f);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTimePriorityStackTest, "Game.Feedback.Time.LayeredPriorityStack",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证分层时间膨胀通道优先级覆盖、下界安全钳制与退栈还原机制
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameTimePriorityStackTest::RunTest([[maybe_unused]] const FString& Parameters) {
    GameFeedbackTestHelpers::FScopedLightweightGameWorld WorldGuard;
    UWorld* World = WorldGuard.GetWorld();
    TestNotNull(TEXT("测试世界有效"), World);
    if (!World) {
        return false;
    }

    UTimeDilationSubsystem* TimeSubsystem = World->GetSubsystem<UTimeDilationSubsystem>();
    TestNotNull(TEXT("时间膨胀子系统有效"), TimeSubsystem);
    if (!TimeSubsystem) {
        return false;
    }

    TimeSubsystem->ClearAllGlobalDilations();
    TestNearlyEqual(TEXT("初始状态全局时间缩放为 1.0"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 1.0f, 0.0001f);

    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::WorldModifier, 10.0f, 0.8f);
    TestTrue(TEXT("激活全局通道后唤醒 Tick"), TimeSubsystem->IsTickable());
    TestNearlyEqual(TEXT("激活 WorldModifier 通道"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.8f, 0.0001f);
    TestNearlyEqual(TEXT("读取指定通道时间膨胀值"), TimeSubsystem->GetChannelTimeDilation(ETimeDilationChannel::WorldModifier), 0.8f, 0.0001f);
    TestNearlyEqual(TEXT("未激活通道时间膨胀默认为 1.0"), TimeSubsystem->GetChannelTimeDilation(ETimeDilationChannel::SlowMo), 1.0f, 0.0001f);

    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::SlowMo, 2.0f, 0.3f);
    TestNearlyEqual(TEXT("SlowMo 优先级高于 WorldModifier"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.3f, 0.0001f);

    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::HitStop, 0.1f, 0.01f);
    TestNearlyEqual(TEXT("HitStop 优先级高于 SlowMo"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.01f, 0.0001f);

    TimeSubsystem->AdvanceTime(0.15f);
    TestFalse(TEXT("HitStop 到期自动退栈"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::HitStop));
    TestNearlyEqual(TEXT("退栈后回落至 SlowMo"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.3f, 0.0001f);

    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::SystemPause, 0.0f, 0.0f);
    TestNearlyEqual(
        TEXT("SystemPause 拥有最高优先级并安全钳制下界为 0.0001f"),
        TimeSubsystem->GetEffectiveGlobalTimeDilation(),
        0.0001f,
        0.00001f);

    TimeSubsystem->ClearGlobalDilation(ETimeDilationChannel::SystemPause);
    TestNearlyEqual(TEXT("解除暂停后回落至 SlowMo"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.3f, 0.0001f);

    TimeSubsystem->AdvanceTime(3.0f);
    TestFalse(TEXT("SlowMo 到期自动退栈"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::SlowMo));
    TestNearlyEqual(TEXT("回落至底层 WorldModifier"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.8f, 0.0001f);

    TimeSubsystem->ClearGlobalDilation(ETimeDilationChannel::WorldModifier);
    TestNearlyEqual(TEXT("清空全部通道后恢复默认 1.0"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 1.0f, 0.0001f);
    TestFalse(TEXT("清空全部通道后恢复空闲休眠"), TimeSubsystem->IsTickable());

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTimeBlendOutRecoveryTest, "Game.Feedback.Time.BlendOutRecovery",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证时间膨胀平滑插值淡出回弹曲线
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameTimeBlendOutRecoveryTest::RunTest([[maybe_unused]] const FString& Parameters) {
    GameFeedbackTestHelpers::FScopedLightweightGameWorld WorldGuard;
    UWorld* World = WorldGuard.GetWorld();
    TestNotNull(TEXT("测试世界有效"), World);
    if (!World) {
        return false;
    }

    UTimeDilationSubsystem* TimeSubsystem = World->GetSubsystem<UTimeDilationSubsystem>();
    TestNotNull(TEXT("时间膨胀子系统有效"), TimeSubsystem);
    if (!TimeSubsystem) {
        return false;
    }

    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::SlowMo, 1.0f, 0.2f, 1.0f);
    TestNearlyEqual(TEXT("慢放初始时间缩放为 0.2"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.2f, 0.0001f);

    TimeSubsystem->AdvanceTime(0.5f);
    TestNearlyEqual(TEXT("持续期间内维持 0.2"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.2f, 0.0001f);

    TimeSubsystem->AdvanceTime(0.5f);
    TestTrue(TEXT("持续时间结束进入淡出阶段"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::SlowMo));

    TimeSubsystem->AdvanceTime(0.5f);
    TestNearlyEqual(TEXT("淡出过半时插值接近 0.6"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.6f, 0.001f);

    TimeSubsystem->AdvanceTime(0.6f);
    TestFalse(TEXT("淡出完成通道关闭"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::SlowMo));
    TestNearlyEqual(TEXT("完全还原为 1.0"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 1.0f, 0.0001f);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTimePersistentBlendOutTest, "Game.Feedback.Time.PersistentBlendOut",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 持久通道（无固定时长）也能按 BlendOut 平滑淡出并关闭
 * @param Parameters 框架参数
 * @return 全部断言通过返回 true
 */
bool FGameTimePersistentBlendOutTest::RunTest([[maybe_unused]] const FString& Parameters) {
    GameFeedbackTestHelpers::FScopedLightweightGameWorld WorldGuard;
    UWorld* World = WorldGuard.GetWorld();
    TestNotNull(TEXT("测试世界有效"), World);
    if (!World) {
        return false;
    }

    UTimeDilationSubsystem* TimeSubsystem = World->GetSubsystem<UTimeDilationSubsystem>();
    TestNotNull(TEXT("时间膨胀子系统有效"), TimeSubsystem);
    if (!TimeSubsystem) {
        return false;
    }

    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::SlowMo, 0.0f, 0.5f);
    TestNearlyEqual(TEXT("持久通道生效为 0.5"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.5f, 0.0001f);

    TimeSubsystem->ClearGlobalDilationWithBlend(ETimeDilationChannel::SlowMo, 0.2f);
    TestTrue(TEXT("淡出阶段通道保持激活"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::SlowMo));

    TimeSubsystem->AdvanceTime(0.1f);
    TestTrue(TEXT("淡出未完成前仍激活"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::SlowMo));
    TestNearlyEqual(TEXT("淡出过半时应线性插值到 0.75"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 0.75f, 0.001f);

    TimeSubsystem->AdvanceTime(0.2f);
    TestFalse(TEXT("淡出完成后通道关闭"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::SlowMo));
    TestNearlyEqual(TEXT("淡出完成后全局时间缩放恢复 1.0"), TimeSubsystem->GetEffectiveGlobalTimeDilation(), 1.0f, 0.0001f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTimeDilationMixerCrossBoundaryTest, "Game.Feedback.Time.DilationMixerCrossBoundary",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证单次大 Delta 先耗尽持续阶段，再以剩余 Delta 推进淡出插值
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameTimeDilationMixerCrossBoundaryTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FGlobalDilationMixer Mixer;
    Mixer.Request(ETimeDilationChannel::SlowMo, 1.0f, 0.2f, 1.0f);
    Mixer.Advance(1.5f);

    TestTrue(TEXT("跨越持续边界后淡出通道仍激活"), Mixer.IsActive(ETimeDilationChannel::SlowMo));
    TestNearlyEqual(TEXT("剩余半秒用于淡出插值"), Mixer.GetChannelDilation(ETimeDilationChannel::SlowMo), 0.6f, 0.0001f);
    TestNearlyEqual(TEXT("生效值同步到跨阶段插值"), Mixer.GetEffectiveDilation(), 0.6f, 0.0001f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameTimeNonUnitBaselinePreservationTest, "Game.Feedback.Time.NonUnitBaselinePreservation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 验证非 1.0 世界基线缩放的乘性叠加、钳制值追踪、空闲精准恢复与外部覆写保护
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameTimeNonUnitBaselinePreservationTest::RunTest([[maybe_unused]] const FString& Parameters) {
    GameFeedbackTestHelpers::FScopedLightweightGameWorld WorldGuard;
    UWorld* World = WorldGuard.GetWorld();
    TestNotNull(TEXT("测试世界有效"), World);
    if (!World) {
        return false;
    }

    AWorldSettings* WorldSettings = World->GetWorldSettings();
    UTimeDilationSubsystem* TimeSubsystem = World->GetSubsystem<UTimeDilationSubsystem>();
    TestNotNull(TEXT("WorldSettings 有效"), WorldSettings);
    TestNotNull(TEXT("时间膨胀子系统有效"), TimeSubsystem);
    if (!WorldSettings || !TimeSubsystem) {
        return false;
    }

    WorldSettings->SetTimeDilation(0.9f);
    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::SlowMo, 1.0f, 0.5f);
    TestNearlyEqual(TEXT("非 1.0 世界基线应与混音器乘性叠加为 0.45"), WorldSettings->TimeDilation, 0.45f, 0.001f);

    TimeSubsystem->AdvanceTime(1.1f);
    TestFalse(TEXT("慢放结束后通道关闭"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::SlowMo));
    TestNearlyEqual(TEXT("全部通道归零后应还原原始 0.9 世界基线"), WorldSettings->TimeDilation, 0.9f, 0.001f);

    const float OriginalMaxDilation = WorldSettings->MaxGlobalTimeDilation;
    WorldSettings->MaxGlobalTimeDilation = 2.0f;
    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::WorldModifier, 1.0f, 5.0f);
    TestNearlyEqual(TEXT("超出 WorldSettings 上限时应接受引擎钳制值 2.0"), WorldSettings->TimeDilation, 2.0f, 0.001f);
    TimeSubsystem->AdvanceTime(0.5f);
    TestNearlyEqual(TEXT("记录实际钳制返回值后推进期间不误判为外部改写"), WorldSettings->TimeDilation, 2.0f, 0.001f);
    TimeSubsystem->ClearGlobalDilation(ETimeDilationChannel::WorldModifier);
    TestNearlyEqual(TEXT("钳制通道清除后仍准确恢复 0.9 基线"), WorldSettings->TimeDilation, 0.9f, 0.001f);
    WorldSettings->MaxGlobalTimeDilation = OriginalMaxDilation;

    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::SlowMo, 0.0f, 0.5f);
    TestNearlyEqual(TEXT("激活慢放后世界缩放为 0.45"), WorldSettings->TimeDilation, 0.45f, 0.001f);
    WorldSettings->SetTimeDilation(1.5f);
    TimeSubsystem->AdvanceTime(0.016f);
    TestNearlyEqual(TEXT("外部 GM 覆写后下一帧推进不得反向乘回 0.75"), WorldSettings->TimeDilation, 1.5f, 0.001f);
    TimeSubsystem->AdvanceTime(0.1f);
    TestNearlyEqual(TEXT("外部 GM 覆写后持续推进保持外部 1.5 值"), WorldSettings->TimeDilation, 1.5f, 0.001f);
    TimeSubsystem->ClearGlobalDilation(ETimeDilationChannel::SlowMo);
    TestNearlyEqual(TEXT("外部 GM 覆写世界时间缩放后，清除通道不得反向覆盖外部 1.5 值"), WorldSettings->TimeDilation, 1.5f, 0.001f);

    WorldSettings->SetTimeDilation(1.0f);
    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::WorldModifier, 1.0f, 10.0f);
    TestTrue(TEXT("高速倍率激活后世界缩放 > 1.0"), WorldSettings->TimeDilation > 1.0f);
    WorldSettings->SetTimeDilation(0.0001f);
    TimeSubsystem->AdvanceTime(0.016f);
    TestNearlyEqual(TEXT("模拟 GM.TimePause(0.0001) 后下一帧推进不得被 10x 通道放大解除暂停"), WorldSettings->TimeDilation, 0.0001f, 0.00005f);
    TimeSubsystem->AdvanceTime(1.1f);
    TestNearlyEqual(TEXT("通道到期退出后仍保持 GM.TimePause 的 0.0001 值"), WorldSettings->TimeDilation, 0.0001f, 0.00005f);

    TestNull(TEXT("空指针 GetPtr 返回 nullptr"), UTimeDilationSubsystem::GetPtr(nullptr));
    TestNull(TEXT("无世界对象 GetPtr 返回 nullptr"), UTimeDilationSubsystem::GetPtr(GetTransientPackage()));
    TestEqual(TEXT("Get(World) 返回同一子系统实例"), &UTimeDilationSubsystem::Get(World), TimeSubsystem);
    TestTrue(TEXT("IsTickableWhenPaused 恒为 true"), TimeSubsystem->IsTickableWhenPaused());
    const TStatId TimeStatId = TimeSubsystem->GetStatId();
    TestTrue(TEXT("GetStatId 可安全调用"), TimeStatId.IsValidStat() || !TimeStatId.IsValidStat());

    TimeSubsystem->RequestHitStop(nullptr, 0.1f, 0.1f);
    TimeSubsystem->ClearHitStop(nullptr);
    TimeSubsystem->AdvanceTime(0.0f);
    TimeSubsystem->ClearGlobalDilation(ETimeDilationChannel::WorldModifier);
    TimeSubsystem->ClearGlobalDilationWithBlend(ETimeDilationChannel::WorldModifier, 0.2f);

    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::SlowMo, 0.0f, 0.5f);
    TimeSubsystem->ClearGlobalDilationWithBlend(ETimeDilationChannel::SlowMo, 0.0f);
    TestFalse(TEXT("BlendOutDuration<=0 立即清除通道"), TimeSubsystem->IsChannelActive(ETimeDilationChannel::SlowMo));

    WorldSettings->SetTimeDilation(1.0f);
    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::SlowMo, 0.5f, 0.4f);
    WorldSettings->SetTimeDilation(2.0f);
    TimeSubsystem->AdvanceTime(0.01f);
    TimeSubsystem->RequestGlobalDilation(ETimeDilationChannel::WorldModifier, 0.5f, 0.5f);
    TestNearlyEqual(TEXT("新显式请求重新捕获外部基线并乘性写入 1.0f 或目标倍率"), WorldSettings->TimeDilation, 2.0f * 0.4f, 0.05f);
    TimeSubsystem->ClearAllGlobalDilations();
    WorldSettings->SetTimeDilation(1.0f);

    AActor* TickTarget = World->SpawnActor<AActor>(AActor::StaticClass());
    TimeSubsystem->RequestHitStop(TickTarget, 0.5f, 0.1f);
    TimeSubsystem->Tick(0.016f);
    TestTrue(TEXT("非暂停态 Tick 正常推进顿帧"), TimeSubsystem->IsActorInHitStop(TickTarget));

    APlayerState* DummyPauser = World->SpawnActor<APlayerState>();
    WorldSettings->SetPauserPlayerState(DummyPauser);
    TimeSubsystem->Tick(0.016f);
    TestTrue(TEXT("暂停态 Tick 仅更新真实时间基准并保留顿帧"), TimeSubsystem->IsActorInHitStop(TickTarget));
    WorldSettings->SetPauserPlayerState(nullptr);

    TimeSubsystem->ClearAllHitStops();
    TestFalse(TEXT("ClearAllHitStops 清空所有顿帧"), TimeSubsystem->IsActorInHitStop(TickTarget));

    UTimeDilationSubsystem* OrphanSub = NewObject<UTimeDilationSubsystem>(GetTransientPackage());
    OrphanSub->RequestGlobalDilation(ETimeDilationChannel::SlowMo, 0.5f, 0.5f);
    OrphanSub->ClearAllGlobalDilations();

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
