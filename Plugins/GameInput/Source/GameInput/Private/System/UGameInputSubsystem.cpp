/**
 * @file UGameInputSubsystem.cpp
 * @brief LocalPlayer 级输入编排门面子系统实现
 */

#include "System/UGameInputSubsystem.h"

#include "Adapters/FEnhancedInputModeAdapter.h"
#include "Adapters/FPlayerControllerModeAdapter.h"
#include "Asset/UGameInputConfig.h"
#include "Config/UGameInputSettings.h"
#include "Context/FInputContextEngineSync.h"
#include "Core/InputErrorCodes.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/PlayerController.h"
#include "GameInputLog.h"
#include "HAL/PlatformTime.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "System/FInputOwnerLeaseRegistry.h"
#include "System/FScopedInputBatch.h"
#include "TimerManager.h"
#include "UObject/UObjectGlobals.h"

UGameInputSubsystem::UGameInputSubsystem() = default;

UGameInputSubsystem::~UGameInputSubsystem() = default;

UGameInputSubsystem* UGameInputSubsystem::Get(const ULocalPlayer* LocalPlayer) {
    if (!IsValid(LocalPlayer)) {
        return nullptr;
    }
    return LocalPlayer->GetSubsystem<UGameInputSubsystem>();
}

UGameInputSubsystem* UGameInputSubsystem::GetFromController(const APlayerController* PlayerController) {
    if (!IsValid(PlayerController)) {
        return nullptr;
    }
    return Get(PlayerController->GetLocalPlayer());
}

void UGameInputSubsystem::Initialize(FSubsystemCollectionBase& Collection) {
    Super::Initialize(Collection);
    Collection.InitializeDependency<UEnhancedInputLocalPlayerSubsystem>();

    ContextEngineSync = MakeShared<FInputContextEngineSync>();
    PlayerControllerAdapter = MakeShared<FPlayerControllerModeAdapter>();
    EnhancedInputAdapter = MakeShared<FEnhancedInputModeAdapter>();
    OwnerLeaseRegistry = MakeShared<FInputOwnerLeaseRegistry>();
    PostGarbageCollectHandle = FCoreUObjectDelegates::GetPostGarbageCollect().AddUObject(
        this,
        &UGameInputSubsystem::HandlePostGarbageCollect
    );

    const UGameInputSettings* Settings = GetDefault<UGameInputSettings>();
    ActiveModeDriver = Settings->ModeDriver;
    bIgnorePressedKeysOnContextChange = Settings->bIgnoreAllPressedKeysOnContextChange;
    bEnforceSplitScreenPlayerZeroCursorOnly = Settings->bEnforceSplitScreenPlayerZeroCursorOnly;

    FInputDeviceTrackerConfig TrackerConfig;
    TrackerConfig.AnalogDeadZone = Settings->AnalogDeviceDeadZone;
    TrackerConfig.MouseMoveThresholdPx = Settings->MouseMoveThresholdPx;
    TrackerConfig.MouseAccumulationDecaySeconds = Settings->MouseAccumulationDecaySeconds;
    TrackerConfig.SwitchCooldownSeconds = Settings->DeviceSwitchCooldownSeconds;
    DeviceTracker.SetConfig(TrackerConfig);

    ModeArbiter.SetBaseMode(FGameInputModeDesc::GameOnly().State);
}

void UGameInputSubsystem::Deinitialize() {
    if (PostGarbageCollectHandle.IsValid()) {
        FCoreUObjectDelegates::GetPostGarbageCollect().Remove(PostGarbageCollectHandle);
        PostGarbageCollectHandle.Reset();
    }

    ClearPendingReplay();
    BatchDepth = 0;
    bBatchContextDirty = false;
    bBatchModeDirty = false;
    bBatchForceModeReapply = false;

    PlayerControllerAdapter->Reset();
    UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub = GetEnhancedInputSubsystem();
    EnhancedInputAdapter->Reset(EnhancedInputSub);
    ContextEngineSync->RemoveAllApplied(
        ContextAssetTable,
        EnhancedInputSub,
        bIgnorePressedKeysOnContextChange
    );
    ContextEngineSync->Reset();

    PlayerControllerAdapter.Reset();
    EnhancedInputAdapter.Reset();
    ContextEngineSync.Reset();
    OwnerLeaseRegistry.Reset();

    ContextAssetTable.Reset();
    ContextStack.Reset();
    ModeArbiter.Reset();
    DeviceTracker.Reset();

    Super::Deinitialize();
}

void UGameInputSubsystem::PlayerControllerChanged(APlayerController* NewPlayerController) {
    Super::PlayerControllerChanged(NewPlayerController);

    ClearPendingReplay();
    const FScopedInputBatch Batch(this);
    CleanupExpiredOwnerLeases();

    ContextEngineSync->InvalidateAppliedCache();
    EnhancedInputAdapter->InvalidateCache();
    ModeArbiter.InvalidateCommittedState();
    RequestSyncContexts();
    RequestSyncMode(true);

    GAME_LOG(
        Verbose,
        TEXT("【GameInput】PlayerControllerChanged 已执行，NewController=%s。"),
        IsValid(NewPlayerController) ? *NewPlayerController->GetName() : TEXT("None")
    );
}

FInputContextToken UGameInputSubsystem::AcquireContext(
    UInputMappingContext* Context,
    EGameInputContextLayer Layer,
    int32 SubPriority,
    FName DebugOwner
) {
    if (!IsValid(Context)) {
        return FInputContextToken();
    }

    const FInputContextHandle Handle = AcquireContextInternal(Context, Layer, SubPriority, DebugOwner);
    return FInputContextToken(this, Handle);
}

FGameInputBlueprintHandle UGameInputSubsystem::AcquireContextForOwner(
    UObject* Owner,
    UInputMappingContext* Context,
    EGameInputContextLayer Layer,
    int32 SubPriority,
    FName DebugOwner
) {
    if (!IsValid(Owner) || !IsValid(Context)) {
        return FGameInputBlueprintHandle();
    }

    const FName ResolvedOwner = DebugOwner.IsNone() ? Owner->GetFName() : DebugOwner;
    const FInputContextHandle Handle = AcquireContextInternal(Context, Layer, SubPriority, ResolvedOwner);
    OwnerLeaseRegistry->TrackContext(Owner, Handle);
    return FGameInputBlueprintHandle::FromPacked(Handle.PackUInt64(), EGameInputHandleKind::Context);
}

FInputLayerSuspendToken UGameInputSubsystem::SuspendLayersUpTo(EGameInputContextLayer MaxBlockedLayer) {
    return FInputLayerSuspendToken(this, AcquireLayerSuspendInternal(MaxBlockedLayer));
}

FGameInputBlueprintHandle UGameInputSubsystem::SuspendLayersUpToForOwner(
    UObject* Owner,
    EGameInputContextLayer MaxBlockedLayer
) {
    if (!IsValid(Owner)) {
        return FGameInputBlueprintHandle();
    }

    const FInputLayerSuspendHandle Handle = AcquireLayerSuspendInternal(MaxBlockedLayer);
    OwnerLeaseRegistry->TrackLayerSuspend(Owner, Handle);
    return FGameInputBlueprintHandle::FromPacked(Handle.PackUInt64(), EGameInputHandleKind::LayerSuspend);
}

FInputModeToken UGameInputSubsystem::AcquireInputMode(const FGameInputModeDesc& Desc) {
    return FInputModeToken(this, AcquireInputModeInternal(Desc));
}

FGameInputBlueprintHandle UGameInputSubsystem::AcquireInputModeForOwner(
    UObject* Owner,
    const FGameInputModeDesc& Desc
) {
    if (!IsValid(Owner)) {
        return FGameInputBlueprintHandle();
    }

    FGameInputModeDesc NormalizedDesc = Desc;
    if (NormalizedDesc.DebugOwnerName.IsNone()) {
        NormalizedDesc.DebugOwnerName = Owner->GetFName();
    }

    const FInputModeHandle Handle = AcquireInputModeInternal(NormalizedDesc);
    OwnerLeaseRegistry->TrackMode(Owner, Handle);
    return FGameInputBlueprintHandle::FromPacked(Handle.PackUInt64(), EGameInputHandleKind::Mode);
}

bool UGameInputSubsystem::ReleaseBlueprintHandle(const FGameInputBlueprintHandle& Handle) {
    if (!Handle.IsValid()) {
        if (Handle.PackedHandle != 0) {
            GAME_LOG(
                Warning,
                TEXT("【GameInput】ReleaseBlueprintHandle 收到未标注有效类型的非零句柄（HandleKind=%d）。"),
                static_cast<int32>(Handle.HandleKind)
            );
        }
        return false;
    }

    switch (Handle.HandleKind) {
        case EGameInputHandleKind::Context:
            return ReleaseContextByHandle(FInputContextHandle::FromPackedUInt64(Handle.ToPacked()));
        case EGameInputHandleKind::LayerSuspend:
            return ReleaseLayerSuspendByHandle(FInputLayerSuspendHandle::FromPackedUInt64(Handle.ToPacked()));
        case EGameInputHandleKind::Mode:
            return ReleaseInputModeByHandle(FInputModeHandle::FromPackedUInt64(Handle.ToPacked()));
        default:
            return false;
    }
}

void UGameInputSubsystem::BeginInputBatch() {
    ++BatchDepth;
}

void UGameInputSubsystem::EndInputBatch() {
    if (BatchDepth <= 0) {
        return;
    }

    --BatchDepth;
    if (BatchDepth > 0) {
        return;
    }

    const bool bShouldSyncContexts = bBatchContextDirty;
    const bool bShouldSyncMode = bBatchModeDirty;
    const bool bForceModeReapply = bBatchForceModeReapply;
    bBatchContextDirty = false;
    bBatchModeDirty = false;
    bBatchForceModeReapply = false;

    if (bShouldSyncContexts) {
        SyncContextsToEngine();
        ContextEngineSync->ReleaseAllUnusedSlots(ContextAssetTable, ContextStack);
    }
    if (bShouldSyncMode) {
        SyncModeToEngine(bForceModeReapply);
    }
}

void UGameInputSubsystem::SetBaseInputMode(const FGameInputModeState& InBaseState) {
    ModeArbiter.SetBaseMode(InBaseState);
    RequestSyncMode(false);
}

void UGameInputSubsystem::SetModeDriverOverride(EGameInputModeDriver InDriver) {
    if (ActiveModeDriver == InDriver) {
        return;
    }

    if (ActiveModeDriver == EGameInputModeDriver::PlayerController) {
        PlayerControllerAdapter->Reset();
    } else if (ActiveModeDriver == EGameInputModeDriver::EnhancedInputTags) {
        EnhancedInputAdapter->Reset(GetEnhancedInputSubsystem());
    }

    ActiveModeDriver = InDriver;
    bSplitScreenCursorSuppressed = false;
    ModeArbiter.InvalidateCommittedState();
    RequestSyncMode(true);

    GAME_LOG(
        Verbose,
        TEXT("【GameInput】切换模式驱动适配器为 %d。"),
        static_cast<int32>(ActiveModeDriver)
    );
}

FGameInputModeState UGameInputSubsystem::GetCurrentModeState() const {
    return ModeArbiter.Evaluate();
}

TArray<FKey> UGameInputSubsystem::QueryKeysForAction(const UInputAction* Action, bool bFilterByActiveDevice) const {
    TArray<FKey> ResultKeys;
    if (!IsValid(Action)) {
        return ResultKeys;
    }

    const UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub = GetEnhancedInputSubsystem();
    if (EnhancedInputSub == nullptr) {
        return ResultKeys;
    }

    ResultKeys = EnhancedInputSub->QueryKeysMappedToAction(Action);
    if (!bFilterByActiveDevice) {
        return ResultKeys;
    }

    const EGameInputDeviceType ActiveDevice = DeviceTracker.GetActiveDeviceType();
    if (ActiveDevice == EGameInputDeviceType::Unknown) {
        return ResultKeys;
    }

    ResultKeys.RemoveAll([ActiveDevice](const FKey& Key) {
        if (ActiveDevice == EGameInputDeviceType::Gamepad) {
            return !Key.IsGamepadKey();
        }
        if (ActiveDevice == EGameInputDeviceType::Touch) {
            return !Key.IsTouch();
        }
        return Key.IsGamepadKey() || Key.IsTouch();
    });
    return ResultKeys;
}

FKey UGameInputSubsystem::QueryPrimaryKeyForAction(const UInputAction* Action, bool bFilterByActiveDevice) const {
    const TArray<FKey> Keys = QueryKeysForAction(Action, bFilterByActiveDevice);
    return Keys.Num() > 0 ? Keys[0] : FKey();
}

FKey UGameInputSubsystem::QueryPrimaryKeyForTag(
    const UGameInputConfig* Config,
    const FGameplayTag& ActionTag,
    bool bFilterByActiveDevice
) const {
    if (!IsValid(Config) || !ActionTag.IsValid()) {
        return FKey();
    }
    return QueryPrimaryKeyForAction(Config->FindActionByTag(ActionTag), bFilterByActiveDevice);
}

bool UGameInputSubsystem::ProcessDeviceEvent(const FGameInputDeviceEvent& Event) {
    const bool bChanged = DeviceTracker.ProcessEvent(Event);
    BroadcastDeviceChangedIfNeeded(bChanged);
    return bChanged;
}

bool UGameInputSubsystem::InjectExternalDeviceState(
    EGameInputDeviceType DeviceType,
    EGameGamepadFamily GamepadFamily,
    FName ReasonName
) {
    const double NowSeconds = FPlatformTime::Seconds();
    const bool bChanged = DeviceTracker.ForceSetDevice(DeviceType, GamepadFamily, NowSeconds, ReasonName);
    BroadcastDeviceChangedIfNeeded(bChanged);
    return bChanged;
}

TGameStatusResult<void> UGameInputSubsystem::ReplayToEngine() {
    ClearPendingReplay();
    CleanupExpiredOwnerLeases();

    UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub = GetEnhancedInputSubsystem();
    if (EnhancedInputSub == nullptr) {
        GAME_LOG(Warning, TEXT("【GameInput】ReplayToEngine 失败：UEnhancedInputLocalPlayerSubsystem 不可用。"));
        return TGameStatusResult<void>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::SubsystemUnavailable,
            TEXT("UEnhancedInputLocalPlayerSubsystem unavailable for replay.")
        );
    }

    if (EnhancedInputSub->GetPlayerInput() == nullptr) {
        const bool bHasPendingEnhancedTags = ActiveModeDriver == EGameInputModeDriver::EnhancedInputTags
            && !ModeArbiter.Evaluate().ModeTags.IsEmpty();
        if (ContextStack.GetActiveLeaseCount() > 0 || bHasPendingEnhancedTags) {
            SchedulePendingReplayIfNeeded();
        }
        GAME_LOG(Verbose, TEXT("【GameInput】ReplayToEngine 延迟：UEnhancedPlayerInput 尚未就绪。"));
        return TGameStatusResult<void>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::SubsystemUnavailable,
            TEXT("UEnhancedPlayerInput unavailable for replay.")
        );
    }

    ContextEngineSync->RemoveAllApplied(ContextAssetTable, EnhancedInputSub, false);
    ContextEngineSync->InvalidateAppliedCache();
    EnhancedInputAdapter->Reset(EnhancedInputSub);
    ModeArbiter.InvalidateCommittedState();
    SyncContextsToEngine();
    ContextEngineSync->ReleaseAllUnusedSlots(ContextAssetTable, ContextStack);
    SyncModeToEngine(true);

    GAME_LOG(Verbose, TEXT("【GameInput】ReplayToEngine 已无损重放上下文栈与输入模式。"));
    return TGameStatusResult<void>::Success();
}

void UGameInputSubsystem::ForceResetAllTransientStates() {
    ClearPendingReplay();
    BatchDepth = 0;
    bBatchContextDirty = false;
    bBatchModeDirty = false;
    bBatchForceModeReapply = false;

    OwnerLeaseRegistry->Reset();
    ContextStack.Reset();
    ModeArbiter.Reset();
    bSplitScreenCursorSuppressed = false;

    PlayerControllerAdapter->Reset();
    UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub = GetEnhancedInputSubsystem();
    EnhancedInputAdapter->Reset(EnhancedInputSub);

    if (EnhancedInputSub != nullptr && EnhancedInputSub->GetPlayerInput() != nullptr) {
        ContextEngineSync->RemoveAllApplied(
            ContextAssetTable,
            EnhancedInputSub,
            bIgnorePressedKeysOnContextChange
        );
    }
    ContextAssetTable.Reset();
    ContextEngineSync->Reset();
    SyncModeToEngine(true);

    GAME_LOG(Log, TEXT("【GameInput】ForceResetAllTransientStates 已重置全部瞬态上下文与模式状态。"));
}

int32 UGameInputSubsystem::CleanupExpiredOwnerLeases() {
    if (OwnerLeaseRegistry->IsEmpty()) {
        return 0;
    }

    TArray<FInputContextHandle> ExpiredContexts;
    TArray<FInputLayerSuspendHandle> ExpiredSuspends;
    TArray<FInputModeHandle> ExpiredModes;
    OwnerLeaseRegistry->DrainExpired(ExpiredContexts, ExpiredSuspends, ExpiredModes);

    int32 CleanedContextCount = 0;
    for (const FInputContextHandle& Handle : ExpiredContexts) {
        if (ContextStack.Release(Handle)) {
            ++CleanedContextCount;
        }
    }

    int32 CleanedSuspendCount = 0;
    for (const FInputLayerSuspendHandle& Handle : ExpiredSuspends) {
        if (ContextStack.ReleaseLayerSuspend(Handle)) {
            ++CleanedSuspendCount;
        }
    }

    int32 CleanedModeCount = 0;
    for (const FInputModeHandle& Handle : ExpiredModes) {
        if (ModeArbiter.Release(Handle)) {
            ++CleanedModeCount;
        }
    }

    if (CleanedContextCount > 0 || CleanedSuspendCount > 0) {
        RequestSyncContexts();
        if (BatchDepth == 0) {
            ContextEngineSync->ReleaseAllUnusedSlots(ContextAssetTable, ContextStack);
        }
    }
    if (CleanedModeCount > 0) {
        RequestSyncMode(false);
    }
    return CleanedContextCount + CleanedSuspendCount + CleanedModeCount;
}

FGameInputDebugSnapshot UGameInputSubsystem::BuildDebugSnapshot() const {
    FGameInputDebugSnapshot Snapshot;
    Snapshot.ActiveModeDriver = ActiveModeDriver;
    Snapshot.EffectiveModeState = ModeArbiter.Evaluate();
    Snapshot.ActiveModeLeaseCount = ModeArbiter.GetActiveLeaseCount();
    Snapshot.ExpiredOwnerLeaseCount = OwnerLeaseRegistry->CountExpired();
    Snapshot.bSplitScreenCursorSuppressed = bSplitScreenCursorSuppressed;
    Snapshot.bHasLayerSuspend = ContextStack.HasActiveLayerSuspend();
    Snapshot.MaxSuspendedLayerPriority = ContextStack.HasActiveLayerSuspend()
        ? ContextStack.GetMaxSuspendedLayer()
        : 0;
    Snapshot.ActiveDeviceType = DeviceTracker.GetActiveDeviceType();
    Snapshot.ActiveGamepadFamily = DeviceTracker.GetActiveGamepadFamily();
    Snapshot.LastDeviceSwitchReason = DeviceTracker.GetLastSwitchReason();

    const TArray<FInputContextEffectiveEntry> EffectiveSet = ContextStack.BuildEffectiveSet();
    Snapshot.ActiveContexts.Reserve(EffectiveSet.Num());
    for (const FInputContextEffectiveEntry& Entry : EffectiveSet) {
        FGameInputContextDebugEntry DebugEntry;
        const int32 AssetIndex = static_cast<int32>(Entry.ContextKey) - 1;
        if (ContextAssetTable.IsValidIndex(AssetIndex) && IsValid(ContextAssetTable[AssetIndex])) {
            DebugEntry.ContextName = ContextAssetTable[AssetIndex]->GetFName();
        }
        DebugEntry.EffectivePriority = Entry.EffectivePriority;
        DebugEntry.ActiveRefCount = Entry.ActiveRefCount;
        DebugEntry.TotalRefCount = Entry.TotalRefCount;
        DebugEntry.bSuspended = Entry.bSuspended;
        DebugEntry.TopDebugOwner = Entry.TopDebugOwner;
        Snapshot.ActiveContexts.Add(DebugEntry);
    }

    return Snapshot;
}

FInputContextHandle UGameInputSubsystem::AcquireContextInternal(
    UInputMappingContext* Context,
    EGameInputContextLayer Layer,
    int32 SubPriority,
    FName DebugOwner
) {
    const FScopedInputBatch Batch(this);
    CleanupExpiredOwnerLeases();

    FInputContextRequest Request;
    Request.ContextKey = ContextEngineSync->RegisterOrFindKey(ContextAssetTable, Context);
    Request.LayerPriority = ToInputContextLayerPriority(Layer);
    Request.SubPriority = SubPriority;
    Request.DebugOwner = DebugOwner;

    const FInputContextHandle Handle = ContextStack.Acquire(Request);
    RequestSyncContexts();
    return Handle;
}

FInputLayerSuspendHandle UGameInputSubsystem::AcquireLayerSuspendInternal(EGameInputContextLayer MaxBlockedLayer) {
    const FScopedInputBatch Batch(this);
    CleanupExpiredOwnerLeases();

    const FInputLayerSuspendHandle Handle =
        ContextStack.SuspendLayersUpTo(ToInputContextLayerPriority(MaxBlockedLayer));
    RequestSyncContexts();
    return Handle;
}

FInputModeHandle UGameInputSubsystem::AcquireInputModeInternal(const FGameInputModeDesc& Desc) {
    const FScopedInputBatch Batch(this);
    CleanupExpiredOwnerLeases();

    const FInputModeHandle Handle = ModeArbiter.Acquire(Desc);
    RequestSyncMode(false);
    return Handle;
}

bool UGameInputSubsystem::ReleaseContextByHandle(FInputContextHandle Handle) {
    uint32 ReleasedContextKey = 0u;
    if (!ContextStack.Release(Handle, &ReleasedContextKey)) {
        return false;
    }

    OwnerLeaseRegistry->UntrackContext(Handle);
    RequestSyncContexts();
    if (BatchDepth == 0) {
        ContextEngineSync->ReleaseUnusedSlot(ContextAssetTable, ContextStack, ReleasedContextKey);
    }
    return true;
}

bool UGameInputSubsystem::ReleaseLayerSuspendByHandle(FInputLayerSuspendHandle Handle) {
    if (!ContextStack.ReleaseLayerSuspend(Handle)) {
        return false;
    }

    OwnerLeaseRegistry->UntrackLayerSuspend(Handle);
    RequestSyncContexts();
    return true;
}

bool UGameInputSubsystem::ReleaseInputModeByHandle(FInputModeHandle Handle) {
    if (!ModeArbiter.Release(Handle)) {
        return false;
    }

    OwnerLeaseRegistry->UntrackMode(Handle);
    RequestSyncMode(false);
    return true;
}

void UGameInputSubsystem::HandlePostGarbageCollect() {
    if (OwnerLeaseRegistry->IsEmpty()) {
        return;
    }

    const int32 CleanedCount = CleanupExpiredOwnerLeases();
    if (CleanedCount > 0) {
        GAME_LOG(
            Warning,
            TEXT("【GameInput】GC 自动回收了 %d 个失效蓝图宿主的输入租约，请检查面板销毁时是否遗漏显式 Release。"),
            CleanedCount
        );
    }
}

void UGameInputSubsystem::RequestSyncContexts() {
    if (BatchDepth > 0) {
        bBatchContextDirty = true;
        return;
    }
    SyncContextsToEngine();
}

void UGameInputSubsystem::RequestSyncMode(bool bForceReapply) {
    if (BatchDepth > 0) {
        bBatchModeDirty = true;
        bBatchForceModeReapply = bBatchForceModeReapply || bForceReapply;
        return;
    }
    SyncModeToEngine(bForceReapply);
}

void UGameInputSubsystem::SyncContextsToEngine() {
    if (ContextEngineSync->SyncToEngine(
            ContextAssetTable,
            ContextStack,
            GetEnhancedInputSubsystem(),
            bIgnorePressedKeysOnContextChange
        )) {
        SchedulePendingReplayIfNeeded();
    }
}

void UGameInputSubsystem::SyncModeToEngine(bool bForceReapply) {
    FGameInputModeState StateToApply;
    if (bForceReapply) {
        ModeArbiter.InvalidateCommittedState();
    }
    if (!ModeArbiter.EvaluateIfChanged(StateToApply)) {
        return;
    }

    bSplitScreenCursorSuppressed = false;
    switch (ActiveModeDriver) {
        case EGameInputModeDriver::PlayerController: {
            ULocalPlayer* LocalPlayer = GetLocalPlayer();
            APlayerController* PC = LocalPlayer != nullptr ? LocalPlayer->PlayerController : nullptr;
            PlayerControllerAdapter->Apply(
                PC,
                StateToApply,
                IsPrimaryLocalPlayer(),
                bEnforceSplitScreenPlayerZeroCursorOnly,
                bSplitScreenCursorSuppressed
            );
            break;
        }
        case EGameInputModeDriver::EnhancedInputTags:
            if (EnhancedInputAdapter->Apply(GetEnhancedInputSubsystem(), StateToApply)) {
                ModeArbiter.InvalidateCommittedState();
                SchedulePendingReplayIfNeeded();
            }
            break;
        case EGameInputModeDriver::External:
            break;
    }

    OnModeStateChangedNative.Broadcast(StateToApply);
    if (OnModeStateChanged.IsBound()) {
        OnModeStateChanged.Broadcast(StateToApply);
    }
}

void UGameInputSubsystem::SchedulePendingReplayIfNeeded() {
    ULocalPlayer* LocalPlayer = GetLocalPlayer();
    UWorld* World = LocalPlayer != nullptr ? LocalPlayer->GetWorld() : nullptr;
    if (World == nullptr && LocalPlayer != nullptr && LocalPlayer->PlayerController != nullptr) {
        World = LocalPlayer->PlayerController->GetWorld();
    }
    if (World == nullptr) {
        return;
    }

    if (PendingReplayTimerHandle.IsValid() && PendingReplayWorldWeak.Get() == World) {
        return;
    }

    ClearPendingReplay();
    PendingReplayWorldWeak = World;
    TWeakObjectPtr<UGameInputSubsystem> WeakSelf(this);
    PendingReplayTimerHandle = World->GetTimerManager().SetTimerForNextTick([WeakSelf]() {
        if (UGameInputSubsystem* Self = WeakSelf.Get()) {
            Self->PendingReplayTimerHandle.Invalidate();
            Self->PendingReplayWorldWeak.Reset();
            Self->ReplayToEngine();
        }
    });

    GAME_LOG(Verbose, TEXT("【GameInput】已调度下一帧延迟重放。"));
}

void UGameInputSubsystem::ClearPendingReplay() {
    if (PendingReplayTimerHandle.IsValid()) {
        if (UWorld* PendingWorld = PendingReplayWorldWeak.Get()) {
            PendingWorld->GetTimerManager().ClearTimer(PendingReplayTimerHandle);
        }
        PendingReplayTimerHandle.Invalidate();
    }
    PendingReplayWorldWeak.Reset();
}

bool UGameInputSubsystem::IsPrimaryLocalPlayer() const {
    const ULocalPlayer* LocalPlayer = GetLocalPlayer();
    if (LocalPlayer == nullptr) {
        return false;
    }

    const UGameInstance* GameInstance = LocalPlayer->GetGameInstance();
    if (GameInstance == nullptr || GameInstance->GetNumLocalPlayers() == 0) {
        return LocalPlayer->GetControllerId() == 0;
    }

    return GameInstance->GetFirstGamePlayer() == LocalPlayer;
}

UEnhancedInputLocalPlayerSubsystem* UGameInputSubsystem::GetEnhancedInputSubsystem() const {
    const ULocalPlayer* LocalPlayer = GetLocalPlayer();
    if (!IsValid(LocalPlayer)) {
        return nullptr;
    }
    return LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
}

void UGameInputSubsystem::BroadcastDeviceChangedIfNeeded(bool bChanged) {
    if (!bChanged) {
        return;
    }

    const EGameInputDeviceType NewDevice = DeviceTracker.GetActiveDeviceType();
    const EGameGamepadFamily NewFamily = DeviceTracker.GetActiveGamepadFamily();
    OnInputDeviceChangedNative.Broadcast(NewDevice, NewFamily);
    if (OnInputDeviceChanged.IsBound()) {
        OnInputDeviceChanged.Broadcast(NewDevice, NewFamily);
    }
}

namespace Game::Input::Detail {

void ReleaseLease(UGameInputSubsystem* Subsystem, FInputContextHandle Handle) {
    Subsystem->ReleaseContextByHandle(Handle);
}

void ReleaseLease(UGameInputSubsystem* Subsystem, FInputLayerSuspendHandle Handle) {
    Subsystem->ReleaseLayerSuspendByHandle(Handle);
}

void ReleaseLease(UGameInputSubsystem* Subsystem, FInputModeHandle Handle) {
    Subsystem->ReleaseInputModeByHandle(Handle);
}

bool IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputContextHandle Handle) noexcept {
    return Subsystem->ContextStack.IsHandleActive(Handle);
}

bool IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputLayerSuspendHandle Handle) noexcept {
    return Subsystem->ContextStack.IsSuspendHandleActive(Handle);
}

bool IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputModeHandle Handle) noexcept {
    return Subsystem->ModeArbiter.IsHandleActive(Handle);
}

}  // namespace Game::Input::Detail
