/**
 * @file FInputContextStack.cpp
 * @brief 纯 C++ IMC 分层上下文栈、引用计数聚合与层屏障屏蔽策略内核实现
 */

#include "Context/FInputContextStack.h"

#include "Algo/Sort.h"

FInputContextHandle FInputContextStack::Acquire(const FInputContextRequest& Request) {
    if (Request.ContextKey == 0u) {
        return FInputContextHandle();
    }

    uint32 SlotIndex = 0u;
    if (FreeLeaseIndices.Num() > 0) {
        SlotIndex = FreeLeaseIndices.Pop(EAllowShrinking::No);
    } else {
        SlotIndex = static_cast<uint32>(LeaseSlots.AddDefaulted());
    }

    FLeaseSlot& Slot = LeaseSlots[static_cast<int32>(SlotIndex)];
    Slot.bActive = true;
    Slot.Sequence = NextSequence++;
    Slot.Request = Request;
    ++ActiveLeaseCount;
    return FInputContextHandle(SlotIndex, Slot.Generation);
}

bool FInputContextStack::Release(FInputContextHandle Handle) {
    if (!Handle.IsValid()) {
        return false;
    }

    const uint32 SlotIndex = Handle.GetIndex();
    if (SlotIndex >= static_cast<uint32>(LeaseSlots.Num())) {
        return false;
    }

    FLeaseSlot& Slot = LeaseSlots[static_cast<int32>(SlotIndex)];
    if (!Slot.bActive || Slot.Generation != Handle.GetGeneration()) {
        return false;
    }

    Slot.bActive = false;
    Slot.Request = FInputContextRequest();
    ++Slot.Generation;
    if (Slot.Generation == 0u) {
        Slot.Generation = 1u;
    }
    FreeLeaseIndices.Add(SlotIndex);
    --ActiveLeaseCount;
    return true;
}

bool FInputContextStack::IsHandleActive(FInputContextHandle Handle) const noexcept {
    if (!Handle.IsValid()) {
        return false;
    }

    const uint32 SlotIndex = Handle.GetIndex();
    if (SlotIndex >= static_cast<uint32>(LeaseSlots.Num())) {
        return false;
    }

    const FLeaseSlot& Slot = LeaseSlots[static_cast<int32>(SlotIndex)];
    return Slot.bActive && Slot.Generation == Handle.GetGeneration();
}

FInputLayerSuspendHandle FInputContextStack::SuspendLayersUpTo(int32 MaxBlockedLayer) {
    uint32 SlotIndex = 0u;
    if (FreeSuspendIndices.Num() > 0) {
        SlotIndex = FreeSuspendIndices.Pop(EAllowShrinking::No);
    } else {
        SlotIndex = static_cast<uint32>(SuspendSlots.AddDefaulted());
    }

    FSuspendSlot& Slot = SuspendSlots[static_cast<int32>(SlotIndex)];
    Slot.bActive = true;
    Slot.MaxBlockedLayer = MaxBlockedLayer;
    ++ActiveSuspendCount;
    return FInputLayerSuspendHandle(SlotIndex, Slot.Generation);
}

bool FInputContextStack::ReleaseLayerSuspend(FInputLayerSuspendHandle Handle) {
    if (!Handle.IsValid()) {
        return false;
    }

    const uint32 SlotIndex = Handle.GetIndex();
    if (SlotIndex >= static_cast<uint32>(SuspendSlots.Num())) {
        return false;
    }

    FSuspendSlot& Slot = SuspendSlots[static_cast<int32>(SlotIndex)];
    if (!Slot.bActive || Slot.Generation != Handle.GetGeneration()) {
        return false;
    }

    Slot.bActive = false;
    Slot.MaxBlockedLayer = 0;
    ++Slot.Generation;
    if (Slot.Generation == 0u) {
        Slot.Generation = 1u;
    }
    FreeSuspendIndices.Add(SlotIndex);
    --ActiveSuspendCount;
    return true;
}

bool FInputContextStack::IsSuspendHandleActive(FInputLayerSuspendHandle Handle) const noexcept {
    if (!Handle.IsValid()) {
        return false;
    }

    const uint32 SlotIndex = Handle.GetIndex();
    if (SlotIndex >= static_cast<uint32>(SuspendSlots.Num())) {
        return false;
    }

    const FSuspendSlot& Slot = SuspendSlots[static_cast<int32>(SlotIndex)];
    return Slot.bActive && Slot.Generation == Handle.GetGeneration();
}

bool FInputContextStack::HasActiveLayerSuspend() const noexcept {
    return ActiveSuspendCount > 0;
}

int32 FInputContextStack::GetMaxSuspendedLayer() const noexcept {
    if (ActiveSuspendCount <= 0) {
        return MIN_int32;
    }

    int32 MaxLayer = MIN_int32;
    for (const FSuspendSlot& Slot : SuspendSlots) {
        if (Slot.bActive && Slot.MaxBlockedLayer > MaxLayer) {
            MaxLayer = Slot.MaxBlockedLayer;
        }
    }
    return MaxLayer;
}

TArray<FInputContextEffectiveEntry> FInputContextStack::BuildEffectiveSet() const {
    TArray<FInputContextEffectiveEntry> Entries;
    if (ActiveLeaseCount <= 0) {
        return Entries;
    }

    const bool bHasSuspend = HasActiveLayerSuspend();
    const int32 MaxSuspendedLayer = GetMaxSuspendedLayer();

    struct FAggregateState {
        FInputContextEffectiveEntry Entry;
        int32 TopActivePriority = MIN_int32;
        uint64 TopActiveSequence = 0u;
        int32 TopAnyPriority = MIN_int32;
        uint64 TopAnySequence = 0u;
    };

    TMap<uint32, FAggregateState> AggregatedByKey;
    AggregatedByKey.Reserve(ActiveLeaseCount);

    for (const FLeaseSlot& Slot : LeaseSlots) {
        if (!Slot.bActive) {
            continue;
        }

        const int32 CombinedPriority = Slot.Request.LayerPriority + Slot.Request.SubPriority;
        const bool bLeaseSuspended = bHasSuspend && Slot.Request.LayerPriority <= MaxSuspendedLayer;

        FAggregateState& Aggregate = AggregatedByKey.FindOrAdd(Slot.Request.ContextKey);
        Aggregate.Entry.ContextKey = Slot.Request.ContextKey;
        ++Aggregate.Entry.TotalRefCount;

        if (CombinedPriority > Aggregate.TopAnyPriority
            || (CombinedPriority == Aggregate.TopAnyPriority && Slot.Sequence > Aggregate.TopAnySequence)) {
            Aggregate.TopAnyPriority = CombinedPriority;
            Aggregate.TopAnySequence = Slot.Sequence;
            if (Aggregate.Entry.ActiveRefCount == 0) {
                Aggregate.Entry.TopDebugOwner = Slot.Request.DebugOwner;
            }
        }

        if (!bLeaseSuspended) {
            ++Aggregate.Entry.ActiveRefCount;
            if (Aggregate.Entry.ActiveRefCount == 1
                || CombinedPriority > Aggregate.TopActivePriority
                || (CombinedPriority == Aggregate.TopActivePriority && Slot.Sequence > Aggregate.TopActiveSequence)) {
                Aggregate.TopActivePriority = CombinedPriority;
                Aggregate.TopActiveSequence = Slot.Sequence;
                Aggregate.Entry.EffectivePriority = CombinedPriority;
                Aggregate.Entry.HighestLayerPriority = Slot.Request.LayerPriority;
                Aggregate.Entry.TopDebugOwner = Slot.Request.DebugOwner;
            }
        }
    }

    Entries.Reserve(AggregatedByKey.Num());
    for (TPair<uint32, FAggregateState>& Pair : AggregatedByKey) {
        FInputContextEffectiveEntry& Entry = Pair.Value.Entry;
        Entry.bSuspended = (Entry.ActiveRefCount == 0);
        if (Entry.bSuspended) {
            Entry.EffectivePriority = Pair.Value.TopAnyPriority;
        }
        Entries.Add(Entry);
    }

    Algo::Sort(Entries, [](const FInputContextEffectiveEntry& A, const FInputContextEffectiveEntry& B) {
        if (A.bSuspended != B.bSuspended) {
            return !A.bSuspended;
        }
        if (A.EffectivePriority != B.EffectivePriority) {
            return A.EffectivePriority > B.EffectivePriority;
        }
        return A.ContextKey < B.ContextKey;
    });

    return Entries;
}

void FInputContextStack::Reset() {
    LeaseSlots.Reset();
    FreeLeaseIndices.Reset();
    SuspendSlots.Reset();
    FreeSuspendIndices.Reset();
    ActiveLeaseCount = 0;
    ActiveSuspendCount = 0;
    NextSequence = 1u;
}
