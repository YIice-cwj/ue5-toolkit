/**
 * @file UGameInputSubsystem.cpp
 * @brief LocalPlayer 级输入编排门面子系统实现
 */

#include "System/UGameInputSubsystem.h"

#include "Adapters/FEnhancedInputModeAdapter.h"
#include "Adapters/FPlayerControllerModeAdapter.h"
#include "Config/UGameInputSettings.h"
#include "Core/InputErrorCodes.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/PlayerController.h"
#include "GameInputLog.h"
#include "HAL/PlatformTime.h"
#include "InputMappingContext.h"
#include "TimerManager.h"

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

    PlayerControllerAdapter = MakeShared<FPlayerControllerModeAdapter>();
    EnhancedInputAdapter = MakeShared<FEnhancedInputModeAdapter>();

    if (const UGameInputSettings* Settings = GetDefault<UGameInputSettings>()) {
        ActiveModeDriver = Settings->ModeDriver;
        bIgnorePressedKeysOnContextChange = Settings->bIgnoreAllPressedKeysOnContextChange;
        bEnforceSplitScreenPlayerZeroCursorOnly = Settings->bEnforceSplitScreenPlayerZeroCursorOnly;

        FInputDeviceTrackerConfig TrackerConfig;
        TrackerConfig.AnalogDeadZone = Settings->AnalogDeviceDeadZone;
        TrackerConfig.MouseMoveThresholdPx = Settings->MouseMoveThresholdPx;
        TrackerConfig.SwitchCooldownSeconds = Settings->DeviceSwitchCooldownSeconds;
        DeviceTracker.SetConfig(TrackerConfig);
    }

    ModeArbiter.SetBaseMode(FGameInputModeDesc::GameOnly().State);
}

void UGameInputSubsystem::Deinitialize() {
    if (PlayerControllerAdapter) {
        PlayerControllerAdapter->Reset(true);
    }
    if (EnhancedInputAdapter) {
        EnhancedInputAdapter->Reset(GetEnhancedInputSubsystem());
    }
    PlayerControllerAdapter.Reset();
    EnhancedInputAdapter.Reset();

    if (UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub = GetEnhancedInputSubsystem()) {
        FModifyContextOptions ModifyOptions;
        ModifyOptions.bIgnoreAllPressedKeysUntilRelease = bIgnorePressedKeysOnContextChange;
        for (const TPair<uint32, int32>& Pair : AppliedContextPriorities) {
            const int32 AssetIndex = static_cast<int32>(Pair.Key) - 1;
            if (ContextAssetTable.IsValidIndex(AssetIndex) && IsValid(ContextAssetTable[AssetIndex])) {
                EnhancedInputSub->RemoveMappingContext(ContextAssetTable[AssetIndex], ModifyOptions);
            }
        }
    }

    AppliedContextPriorities.Reset();
    ContextAssetTable.Reset();
    OwnerContextLeases.Reset();
    OwnerSuspendLeases.Reset();
    OwnerModeLeases.Reset();
    ContextStack.Reset();
    ModeArbiter.Reset();
    DeviceTracker.Reset();
    bPendingReplayScheduled = false;

    Super::Deinitialize();
}

void UGameInputSubsystem::PlayerControllerChanged(APlayerController* NewPlayerController) {
    Super::PlayerControllerChanged(NewPlayerController);

    CleanupExpiredOwnerLeases();
    AppliedContextPriorities.Reset();
    ModeArbiter.InvalidateCommittedState();
    SyncContextsToEngine();
    SyncModeToEngine(true);

    if (IsValid(NewPlayerController)) {
        if (UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub = GetEnhancedInputSubsystem()) {
            if (EnhancedInputSub->GetPlayerInput() == nullptr) {
                SchedulePendingReplayIfNeeded();
            }
        }
    }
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

    CleanupExpiredOwnerLeases();

    FInputContextRequest Request;
    Request.ContextKey = RegisterOrFindContextKey(Context);
    Request.LayerPriority = ToInputContextLayerPriority(Layer);
    Request.SubPriority = SubPriority;
    Request.DebugOwner = DebugOwner;

    const FInputContextHandle Handle = ContextStack.Acquire(Request);
    if (!Handle.IsValid()) {
        return FInputContextToken();
    }

    SyncContextsToEngine();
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

    CleanupExpiredOwnerLeases();

    FInputContextRequest Request;
    Request.ContextKey = RegisterOrFindContextKey(Context);
    Request.LayerPriority = ToInputContextLayerPriority(Layer);
    Request.SubPriority = SubPriority;
    Request.DebugOwner = DebugOwner.IsNone() ? Owner->GetFName() : DebugOwner;

    const FInputContextHandle Handle = ContextStack.Acquire(Request);
    if (!Handle.IsValid()) {
        return FGameInputBlueprintHandle();
    }

    OwnerContextLeases.Add(FOwnerContextLease{ Owner, Handle });
    SyncContextsToEngine();
    return FGameInputBlueprintHandle::FromPacked(Handle.PackUInt64());
}

bool UGameInputSubsystem::ReleaseContextByHandle(FInputContextHandle Handle) {
    if (!ContextStack.Release(Handle)) {
        return false;
    }

    OwnerContextLeases.RemoveAll([Handle](const FOwnerContextLease& Lease) {
        return Lease.Handle == Handle;
    });

    SyncContextsToEngine();
    return true;
}

bool UGameInputSubsystem::ReleaseContextHandle(const FGameInputBlueprintHandle& Handle) {
    if (!Handle.IsValid()) {
        return false;
    }
    return ReleaseContextByHandle(FInputContextHandle::FromPackedUInt64(Handle.ToPacked()));
}

bool UGameInputSubsystem::IsContextHandleActive(FInputContextHandle Handle) const {
    return ContextStack.IsHandleActive(Handle);
}

FInputLayerSuspendToken UGameInputSubsystem::SuspendLayersUpTo(EGameInputContextLayer MaxBlockedLayer) {
    CleanupExpiredOwnerLeases();

    const FInputLayerSuspendHandle Handle =
        ContextStack.SuspendLayersUpTo(ToInputContextLayerPriority(MaxBlockedLayer));
    if (!Handle.IsValid()) {
        return FInputLayerSuspendToken();
    }

    SyncContextsToEngine();
    return FInputLayerSuspendToken(this, Handle);
}

FGameInputBlueprintHandle UGameInputSubsystem::SuspendLayersUpToForOwner(
    UObject* Owner,
    EGameInputContextLayer MaxBlockedLayer
) {
    if (!IsValid(Owner)) {
        return FGameInputBlueprintHandle();
    }

    CleanupExpiredOwnerLeases();

    const FInputLayerSuspendHandle Handle =
        ContextStack.SuspendLayersUpTo(ToInputContextLayerPriority(MaxBlockedLayer));
    if (!Handle.IsValid()) {
        return FGameInputBlueprintHandle();
    }

    OwnerSuspendLeases.Add(FOwnerSuspendLease{ Owner, Handle });
    SyncContextsToEngine();
    return FGameInputBlueprintHandle::FromPacked(Handle.PackUInt64());
}

bool UGameInputSubsystem::ReleaseLayerSuspendByHandle(FInputLayerSuspendHandle Handle) {
    if (!ContextStack.ReleaseLayerSuspend(Handle)) {
        return false;
    }

    OwnerSuspendLeases.RemoveAll([Handle](const FOwnerSuspendLease& Lease) {
        return Lease.Handle == Handle;
    });

    SyncContextsToEngine();
    return true;
}

bool UGameInputSubsystem::ReleaseLayerSuspendHandle(const FGameInputBlueprintHandle& Handle) {
    if (!Handle.IsValid()) {
        return false;
    }
    return ReleaseLayerSuspendByHandle(FInputLayerSuspendHandle::FromPackedUInt64(Handle.ToPacked()));
}

bool UGameInputSubsystem::IsLayerSuspendHandleActive(FInputLayerSuspendHandle Handle) const {
    return ContextStack.IsSuspendHandleActive(Handle);
}

FInputModeToken UGameInputSubsystem::AcquireInputMode(const FGameInputModeDesc& Desc) {
    CleanupExpiredOwnerLeases();

    const FInputModeHandle Handle = ModeArbiter.Acquire(Desc);
    if (!Handle.IsValid()) {
        return FInputModeToken();
    }

    SyncModeToEngine(false);
    return FInputModeToken(this, Handle);
}

FGameInputBlueprintHandle UGameInputSubsystem::AcquireInputModeForOwner(
    UObject* Owner,
    const FGameInputModeDesc& Desc
) {
    if (!IsValid(Owner)) {
        return FGameInputBlueprintHandle();
    }

    CleanupExpiredOwnerLeases();

    FGameInputModeDesc NormalizedDesc = Desc;
    if (NormalizedDesc.DebugOwnerName.IsNone()) {
        NormalizedDesc.DebugOwnerName = Owner->GetFName();
    }

    const FInputModeHandle Handle = ModeArbiter.Acquire(NormalizedDesc);
    if (!Handle.IsValid()) {
        return FGameInputBlueprintHandle();
    }

    OwnerModeLeases.Add(FOwnerModeLease{ Owner, Handle });
    SyncModeToEngine(false);
    return FGameInputBlueprintHandle::FromPacked(Handle.PackUInt64());
}

bool UGameInputSubsystem::ReleaseInputModeByHandle(FInputModeHandle Handle) {
    if (!ModeArbiter.Release(Handle)) {
        return false;
    }

    OwnerModeLeases.RemoveAll([Handle](const FOwnerModeLease& Lease) {
        return Lease.Handle == Handle;
    });

    SyncModeToEngine(false);
    return true;
}

bool UGameInputSubsystem::ReleaseInputModeHandle(const FGameInputBlueprintHandle& Handle) {
    if (!Handle.IsValid()) {
        return false;
    }
    return ReleaseInputModeByHandle(FInputModeHandle::FromPackedUInt64(Handle.ToPacked()));
}

bool UGameInputSubsystem::IsInputModeHandleActive(FInputModeHandle Handle) const {
    return ModeArbiter.IsHandleActive(Handle);
}

void UGameInputSubsystem::SetBaseInputMode(const FGameInputModeState& InBaseState) {
    ModeArbiter.SetBaseMode(InBaseState);
    SyncModeToEngine(false);
}

void UGameInputSubsystem::SetModeDriverOverride(EGameInputModeDriver InDriver) {
    if (ActiveModeDriver == InDriver) {
        return;
    }

    if (ActiveModeDriver == EGameInputModeDriver::PlayerController && PlayerControllerAdapter) {
        PlayerControllerAdapter->Reset(true);
    } else if (ActiveModeDriver == EGameInputModeDriver::EnhancedInputTags && EnhancedInputAdapter) {
        EnhancedInputAdapter->Reset(GetEnhancedInputSubsystem());
    }

    ActiveModeDriver = InDriver;
    bSplitScreenCursorSuppressed = false;
    ModeArbiter.InvalidateCommittedState();
    SyncModeToEngine(true);
}

FGameInputModeState UGameInputSubsystem::GetCurrentModeState() const {
    return ModeArbiter.Evaluate();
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
    CleanupExpiredOwnerLeases();

    UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub = GetEnhancedInputSubsystem();
    if (EnhancedInputSub == nullptr) {
        return TGameStatusResult<void>::Failure(
            Game::ModuleId::Input,
            Game::InputErrorCodes::SubsystemUnavailable,
            TEXT("UEnhancedInputLocalPlayerSubsystem unavailable for replay.")
        );
    }

    AppliedContextPriorities.Reset();
    ModeArbiter.InvalidateCommittedState();
    SyncContextsToEngine();
    SyncModeToEngine(true);
    return TGameStatusResult<void>::Success();
}

void UGameInputSubsystem::ForceResetAllTransientStates() {
    OwnerContextLeases.Reset();
    OwnerSuspendLeases.Reset();
    OwnerModeLeases.Reset();
    ContextStack.Reset();
    ModeArbiter.Reset();
    bSplitScreenCursorSuppressed = false;

    if (PlayerControllerAdapter) {
        PlayerControllerAdapter->Reset(true);
    }
    if (EnhancedInputAdapter) {
        EnhancedInputAdapter->Reset(GetEnhancedInputSubsystem());
    }
    PlayerControllerAdapter.Reset();
    EnhancedInputAdapter.Reset();

    SyncContextsToEngine();
    SyncModeToEngine(true);
}

int32 UGameInputSubsystem::CleanupExpiredOwnerLeases() {
    int32 CleanedCount = 0;

    for (int32 Index = OwnerContextLeases.Num() - 1; Index >= 0; --Index) {
        if (!OwnerContextLeases[Index].OwnerWeak.IsValid()) {
            const FInputContextHandle StaleHandle = OwnerContextLeases[Index].Handle;
            OwnerContextLeases.RemoveAtSwap(Index, EAllowShrinking::No);
            if (ContextStack.Release(StaleHandle)) {
                ++CleanedCount;
            }
        }
    }

    for (int32 Index = OwnerSuspendLeases.Num() - 1; Index >= 0; --Index) {
        if (!OwnerSuspendLeases[Index].OwnerWeak.IsValid()) {
            const FInputLayerSuspendHandle StaleHandle = OwnerSuspendLeases[Index].Handle;
            OwnerSuspendLeases.RemoveAtSwap(Index, EAllowShrinking::No);
            if (ContextStack.ReleaseLayerSuspend(StaleHandle)) {
                ++CleanedCount;
            }
        }
    }

    for (int32 Index = OwnerModeLeases.Num() - 1; Index >= 0; --Index) {
        if (!OwnerModeLeases[Index].OwnerWeak.IsValid()) {
            const FInputModeHandle StaleHandle = OwnerModeLeases[Index].Handle;
            OwnerModeLeases.RemoveAtSwap(Index, EAllowShrinking::No);
            if (ModeArbiter.Release(StaleHandle)) {
                ++CleanedCount;
            }
        }
    }

    if (CleanedCount > 0) {
        SyncContextsToEngine();
        SyncModeToEngine(false);
    }
    return CleanedCount;
}

FGameInputDebugSnapshot UGameInputSubsystem::BuildDebugSnapshot() {
    CleanupExpiredOwnerLeases();

    FGameInputDebugSnapshot Snapshot;
    Snapshot.ActiveModeDriver = ActiveModeDriver;
    Snapshot.EffectiveModeState = ModeArbiter.Evaluate();
    Snapshot.ActiveModeLeaseCount = ModeArbiter.GetActiveLeaseCount();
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

uint32 UGameInputSubsystem::RegisterOrFindContextKey(UInputMappingContext* Context) {
    for (int32 Index = 0; Index < ContextAssetTable.Num(); ++Index) {
        if (ContextAssetTable[Index] == Context) {
            return static_cast<uint32>(Index + 1);
        }
    }

    const int32 NewIndex = ContextAssetTable.Add(Context);
    return static_cast<uint32>(NewIndex + 1);
}

void UGameInputSubsystem::SyncContextsToEngine() {
    UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub = GetEnhancedInputSubsystem();
    if (EnhancedInputSub == nullptr) {
        return;
    }

    const TArray<FInputContextEffectiveEntry> EffectiveSet = ContextStack.BuildEffectiveSet();
    TMap<uint32, int32> DesiredPriorities;
    DesiredPriorities.Reserve(EffectiveSet.Num());
    for (const FInputContextEffectiveEntry& Entry : EffectiveSet) {
        if (!Entry.bSuspended && Entry.ActiveRefCount > 0) {
            DesiredPriorities.Add(Entry.ContextKey, Entry.EffectivePriority);
        }
    }

    FModifyContextOptions ModifyOptions;
    ModifyOptions.bIgnoreAllPressedKeysUntilRelease = bIgnorePressedKeysOnContextChange;

    TArray<uint32> KeysToRemove;
    for (const TPair<uint32, int32>& AppliedPair : AppliedContextPriorities) {
        const int32* DesiredPriority = DesiredPriorities.Find(AppliedPair.Key);
        if (DesiredPriority == nullptr || *DesiredPriority != AppliedPair.Value) {
            KeysToRemove.Add(AppliedPair.Key);
        }
    }

    for (const uint32 KeyToRemove : KeysToRemove) {
        const int32 AssetIndex = static_cast<int32>(KeyToRemove) - 1;
        if (ContextAssetTable.IsValidIndex(AssetIndex) && IsValid(ContextAssetTable[AssetIndex])) {
            EnhancedInputSub->RemoveMappingContext(ContextAssetTable[AssetIndex], ModifyOptions);
        }
        AppliedContextPriorities.Remove(KeyToRemove);
    }

    for (const TPair<uint32, int32>& DesiredPair : DesiredPriorities) {
        const int32* AppliedPriority = AppliedContextPriorities.Find(DesiredPair.Key);
        if (AppliedPriority != nullptr && *AppliedPriority == DesiredPair.Value) {
            continue;
        }
        const int32 AssetIndex = static_cast<int32>(DesiredPair.Key) - 1;
        if (ContextAssetTable.IsValidIndex(AssetIndex) && IsValid(ContextAssetTable[AssetIndex])) {
            EnhancedInputSub->AddMappingContext(ContextAssetTable[AssetIndex], DesiredPair.Value, ModifyOptions);
            AppliedContextPriorities.Add(DesiredPair.Key, DesiredPair.Value);
        }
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
            if (PlayerControllerAdapter) {
                PlayerControllerAdapter->Apply(
                    PC,
                    StateToApply,
                    IsPrimaryLocalPlayer(),
                    bEnforceSplitScreenPlayerZeroCursorOnly,
                    bSplitScreenCursorSuppressed
                );
            }
            break;
        }
        case EGameInputModeDriver::EnhancedInputTags: {
            if (EnhancedInputAdapter) {
                EnhancedInputAdapter->Apply(GetEnhancedInputSubsystem(), StateToApply);
            }
            break;
        }
        case EGameInputModeDriver::External:
            break;
    }

    OnModeStateChangedNative.Broadcast(StateToApply);
    OnModeStateChanged.Broadcast(StateToApply);
}

void UGameInputSubsystem::SchedulePendingReplayIfNeeded() {
    if (bPendingReplayScheduled) {
        return;
    }

    ULocalPlayer* LocalPlayer = GetLocalPlayer();
    UWorld* World = LocalPlayer != nullptr ? LocalPlayer->GetWorld() : nullptr;
    if (World == nullptr) {
        return;
    }

    bPendingReplayScheduled = true;
    TWeakObjectPtr<UGameInputSubsystem> WeakSelf(this);
    World->GetTimerManager().SetTimerForNextTick([WeakSelf]() {
        if (UGameInputSubsystem* Self = WeakSelf.Get()) {
            Self->bPendingReplayScheduled = false;
            Self->ReplayToEngine();
        }
    });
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
    OnInputDeviceChanged.Broadcast(NewDevice, NewFamily);
}
