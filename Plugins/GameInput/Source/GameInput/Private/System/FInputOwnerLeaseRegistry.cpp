/**
 * @file FInputOwnerLeaseRegistry.cpp
 * @brief 蓝图宿主弱引用租约追踪与过期巡检私有注册表实现
 */

#include "System/FInputOwnerLeaseRegistry.h"

#include "UObject/Object.h"

namespace {

template <typename TLeaseArray, typename THandle>
void UntrackByHandle(TLeaseArray& Leases, THandle Handle) {
    for (int32 Index = 0; Index < Leases.Num(); ++Index) {
        if (Leases[Index].Handle == Handle) {
            Leases.RemoveAtSwap(Index, EAllowShrinking::No);
            return;
        }
    }
}

template <typename TLeaseArray>
int32 CountExpiredInArray(const TLeaseArray& Leases) noexcept {
    int32 Count = 0;
    for (const auto& Lease : Leases) {
        if (!Lease.OwnerWeak.IsValid()) {
            ++Count;
        }
    }
    return Count;
}

template <typename TLeaseArray, typename THandle>
void DrainExpiredFromArray(TLeaseArray& Leases, TArray<THandle>& OutExpired) {
    for (int32 Index = Leases.Num() - 1; Index >= 0; --Index) {
        if (!Leases[Index].OwnerWeak.IsValid()) {
            OutExpired.Add(Leases[Index].Handle);
            Leases.RemoveAtSwap(Index, EAllowShrinking::No);
        }
    }
}

}  // namespace

void FInputOwnerLeaseRegistry::TrackContext(UObject* Owner, FInputContextHandle Handle) {
    ContextLeases.Add(TOwnerLease<FInputContextHandle>{ Owner, Handle });
}

void FInputOwnerLeaseRegistry::TrackLayerSuspend(UObject* Owner, FInputLayerSuspendHandle Handle) {
    SuspendLeases.Add(TOwnerLease<FInputLayerSuspendHandle>{ Owner, Handle });
}

void FInputOwnerLeaseRegistry::TrackMode(UObject* Owner, FInputModeHandle Handle) {
    ModeLeases.Add(TOwnerLease<FInputModeHandle>{ Owner, Handle });
}

void FInputOwnerLeaseRegistry::UntrackContext(FInputContextHandle Handle) {
    UntrackByHandle(ContextLeases, Handle);
}

void FInputOwnerLeaseRegistry::UntrackLayerSuspend(FInputLayerSuspendHandle Handle) {
    UntrackByHandle(SuspendLeases, Handle);
}

void FInputOwnerLeaseRegistry::UntrackMode(FInputModeHandle Handle) {
    UntrackByHandle(ModeLeases, Handle);
}

bool FInputOwnerLeaseRegistry::IsEmpty() const noexcept {
    return ContextLeases.IsEmpty() && SuspendLeases.IsEmpty() && ModeLeases.IsEmpty();
}

int32 FInputOwnerLeaseRegistry::CountExpired() const noexcept {
    return CountExpiredInArray(ContextLeases)
        + CountExpiredInArray(SuspendLeases)
        + CountExpiredInArray(ModeLeases);
}

void FInputOwnerLeaseRegistry::DrainExpired(
    TArray<FInputContextHandle>& OutContexts,
    TArray<FInputLayerSuspendHandle>& OutSuspends,
    TArray<FInputModeHandle>& OutModes
) {
    DrainExpiredFromArray(ContextLeases, OutContexts);
    DrainExpiredFromArray(SuspendLeases, OutSuspends);
    DrainExpiredFromArray(ModeLeases, OutModes);
}

void FInputOwnerLeaseRegistry::Reset() {
    ContextLeases.Reset();
    SuspendLeases.Reset();
    ModeLeases.Reset();
}
