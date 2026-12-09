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

    return LeaseSlots.Emplace(FContextLeaseRecord{ NextSequence++, Request });
}

bool FInputContextStack::Release(FInputContextHandle Handle, uint32* OutReleasedContextKey) {
    if (const FContextLeaseRecord* Record = LeaseSlots.Find(Handle)) {
        if (OutReleasedContextKey != nullptr) {
            *OutReleasedContextKey = Record->Request.ContextKey;
        }
        return LeaseSlots.Remove(Handle);
    }
    return false;
}

bool FInputContextStack::IsHandleActive(FInputContextHandle Handle) const noexcept {
    return LeaseSlots.IsValidHandle(Handle);
}

FInputLayerSuspendHandle FInputContextStack::SuspendLayersUpTo(int32 MaxBlockedLayer) {
    return SuspendSlots.Emplace(FSuspendRecord{ MaxBlockedLayer });
}

bool FInputContextStack::ReleaseLayerSuspend(FInputLayerSuspendHandle Handle) {
    return SuspendSlots.Remove(Handle);
}

bool FInputContextStack::IsSuspendHandleActive(FInputLayerSuspendHandle Handle) const noexcept {
    return SuspendSlots.IsValidHandle(Handle);
}

bool FInputContextStack::HasActiveLayerSuspend() const noexcept {
    return !SuspendSlots.IsEmpty();
}

int32 FInputContextStack::GetContextKeyLeaseCount(uint32 ContextKey) const noexcept {
    if (ContextKey == 0u) {
        return 0;
    }

    int32 Count = 0;
    for (const FContextLeaseRecord& Record : LeaseSlots.GetDenseValues()) {
        if (Record.Request.ContextKey == ContextKey) {
            ++Count;
        }
    }
    return Count;
}

int32 FInputContextStack::GetMaxSuspendedLayer() const noexcept {
    int32 MaxLayer = MIN_int32;
    for (const FSuspendRecord& Record : SuspendSlots.GetDenseValues()) {
        MaxLayer = FMath::Max(MaxLayer, Record.MaxBlockedLayer);
    }
    return MaxLayer;
}

TArray<FInputContextEffectiveEntry> FInputContextStack::BuildEffectiveSet() const {
    TArray<FInputContextEffectiveEntry> Entries;
    if (LeaseSlots.IsEmpty()) {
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
        FName TopAnyDebugOwner = NAME_None;
    };

    TArray<FAggregateState, TInlineAllocator<16>> Aggregated;
    auto FindOrAddAggregate = [&Aggregated](uint32 ContextKey) -> FAggregateState& {
        for (FAggregateState& Item : Aggregated) {
            if (Item.Entry.ContextKey == ContextKey) {
                return Item;
            }
        }
        FAggregateState& Added = Aggregated.AddDefaulted_GetRef();
        Added.Entry.ContextKey = ContextKey;
        return Added;
    };
    auto IsHigherRank = [](int32 Priority, uint64 Sequence, int32 BestPriority, uint64 BestSequence) -> bool {
        return Priority > BestPriority || (Priority == BestPriority && Sequence > BestSequence);
    };

    for (const FContextLeaseRecord& Record : LeaseSlots.GetDenseValues()) {
        const int32 CombinedPriority = Record.Request.LayerPriority + Record.Request.SubPriority;
        const bool bLeaseSuspended = bHasSuspend && Record.Request.LayerPriority <= MaxSuspendedLayer;

        FAggregateState& Aggregate = FindOrAddAggregate(Record.Request.ContextKey);
        ++Aggregate.Entry.TotalRefCount;

        if (IsHigherRank(CombinedPriority, Record.Sequence, Aggregate.TopAnyPriority, Aggregate.TopAnySequence)) {
            Aggregate.TopAnyPriority = CombinedPriority;
            Aggregate.TopAnySequence = Record.Sequence;
            Aggregate.TopAnyDebugOwner = Record.Request.DebugOwner;
        }

        if (!bLeaseSuspended) {
            ++Aggregate.Entry.ActiveRefCount;
            if (IsHigherRank(CombinedPriority, Record.Sequence, Aggregate.TopActivePriority, Aggregate.TopActiveSequence)) {
                Aggregate.TopActivePriority = CombinedPriority;
                Aggregate.TopActiveSequence = Record.Sequence;
                Aggregate.Entry.EffectivePriority = CombinedPriority;
                Aggregate.Entry.TopDebugOwner = Record.Request.DebugOwner;
            }
        }
    }

    Entries.Reserve(Aggregated.Num());
    for (FAggregateState& Item : Aggregated) {
        FInputContextEffectiveEntry& Entry = Item.Entry;
        Entry.bSuspended = (Entry.ActiveRefCount == 0);
        if (Entry.bSuspended) {
            Entry.EffectivePriority = Item.TopAnyPriority;
            Entry.TopDebugOwner = Item.TopAnyDebugOwner;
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
    SuspendSlots.Reset();
    NextSequence = 1u;
}
