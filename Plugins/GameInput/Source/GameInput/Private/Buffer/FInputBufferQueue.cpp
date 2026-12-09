/**
 * @file FInputBufferQueue.cpp
 * @brief 独立纯 C++ 动作级输入缓冲队列实现
 */

#include "Buffer/FInputBufferQueue.h"

#include "Math/UnrealMathUtility.h"

FInputBufferQueue::FInputBufferQueue(int32 InMaxCapacity)
    : MaxCapacity(FMath::Max(1, InMaxCapacity)) {
}

bool FInputBufferQueue::BufferAction(
    const FGameplayTag& ActionTag,
    double Now,
    double WindowSeconds,
    int32 Priority,
    const FInputActionValue& Value,
    EGameInputClockMode ClockMode
) {
    if (!ActionTag.IsValid() || !FMath::IsFinite(Now) || !FMath::IsFinite(WindowSeconds) || WindowSeconds <= 0.0) {
        return false;
    }

    PurgeExpired(Now, ClockMode);

    const double NewExpireTime = Now + WindowSeconds;
    for (FBufferedSlot& Existing : Entries) {
        if (Existing.Entry.ActionTag == ActionTag) {
            Existing.Entry.Priority = Priority;
            Existing.Entry.EnqueueTime = Now;
            Existing.Entry.ExpireTime = NewExpireTime;
            Existing.Entry.ClockMode = ClockMode;
            Existing.Entry.ActionValue = Value;
            Existing.Sequence = NextSequence++;
            return true;
        }
    }

    if (Entries.Num() >= MaxCapacity) {
        const int32 VictimIdx = FindVictimIndex();
        if (Priority < Entries[VictimIdx].Entry.Priority) {
            return false;
        }
        Entries.RemoveAtSwap(VictimIdx, EAllowShrinking::No);
    }

    FBufferedSlot NewSlot;
    NewSlot.Entry.ActionTag = ActionTag;
    NewSlot.Entry.Priority = Priority;
    NewSlot.Entry.EnqueueTime = Now;
    NewSlot.Entry.ExpireTime = NewExpireTime;
    NewSlot.Entry.ClockMode = ClockMode;
    NewSlot.Entry.ActionValue = Value;
    NewSlot.Sequence = NextSequence++;
    Entries.Add(MoveTemp(NewSlot));
    return true;
}

bool FInputBufferQueue::ConsumeAction(
    const FGameplayTag& ActionTag,
    double Now,
    FBufferedInputEntry& OutEntry,
    EGameInputClockMode ClockMode
) {
    if (!ActionTag.IsValid() || !FMath::IsFinite(Now)) {
        return false;
    }

    PurgeExpired(Now, ClockMode);

    for (int32 Index = 0; Index < Entries.Num(); ++Index) {
        if (Entries[Index].Entry.ActionTag == ActionTag && Entries[Index].Entry.ClockMode == ClockMode) {
            OutEntry = Entries[Index].Entry;
            Entries.RemoveAtSwap(Index, EAllowShrinking::No);
            return true;
        }
    }
    return false;
}

bool FInputBufferQueue::ConsumeBestAction(
    const FGameplayTagContainer& AllowedTags,
    double Now,
    FBufferedInputEntry& OutEntry,
    EGameInputClockMode ClockMode
) {
    if (AllowedTags.IsEmpty() || !FMath::IsFinite(Now)) {
        return false;
    }

    PurgeExpired(Now, ClockMode);

    const int32 BestIndex = FindBestMatchIndex(AllowedTags, Now, ClockMode);
    if (BestIndex == INDEX_NONE) {
        return false;
    }

    OutEntry = Entries[BestIndex].Entry;
    Entries.RemoveAtSwap(BestIndex, EAllowShrinking::No);
    return true;
}

bool FInputBufferQueue::PeekBestAction(
    const FGameplayTagContainer& AllowedTags,
    double Now,
    FBufferedInputEntry& OutEntry,
    EGameInputClockMode ClockMode
) const {
    if (AllowedTags.IsEmpty() || !FMath::IsFinite(Now)) {
        return false;
    }

    const int32 BestIndex = FindBestMatchIndex(AllowedTags, Now, ClockMode);
    if (BestIndex == INDEX_NONE) {
        return false;
    }

    OutEntry = Entries[BestIndex].Entry;
    return true;
}

int32 FInputBufferQueue::PurgeExpired(double Now, EGameInputClockMode ClockMode) {
    if (!FMath::IsFinite(Now)) {
        return 0;
    }

    int32 RemovedCount = 0;
    for (int32 Index = Entries.Num() - 1; Index >= 0; --Index) {
        const FBufferedInputEntry& Entry = Entries[Index].Entry;
        if (Entry.ClockMode == ClockMode && Entry.ExpireTime <= Now) {
            Entries.RemoveAtSwap(Index, EAllowShrinking::No);
            ++RemovedCount;
        }
    }
    return RemovedCount;
}

int32 FInputBufferQueue::ClearAction(const FGameplayTag& ActionTag) {
    if (!ActionTag.IsValid()) {
        return 0;
    }

    int32 RemovedCount = 0;
    for (int32 Index = Entries.Num() - 1; Index >= 0; --Index) {
        if (Entries[Index].Entry.ActionTag == ActionTag) {
            Entries.RemoveAtSwap(Index, EAllowShrinking::No);
            ++RemovedCount;
        }
    }
    return RemovedCount;
}

void FInputBufferQueue::ClearAll() {
    Entries.Reset();
}

void FInputBufferQueue::SetMaxCapacity(int32 InMaxCapacity) {
    MaxCapacity = FMath::Max(1, InMaxCapacity);
    while (Entries.Num() > MaxCapacity) {
        Entries.RemoveAtSwap(FindVictimIndex(), EAllowShrinking::No);
    }
}

int32 FInputBufferQueue::FindVictimIndex() const noexcept {
    int32 VictimIdx = 0;
    for (int32 Index = 1; Index < Entries.Num(); ++Index) {
        const FBufferedSlot& Candidate = Entries[Index];
        const FBufferedSlot& CurrentVictim = Entries[VictimIdx];
        if (Candidate.Entry.Priority < CurrentVictim.Entry.Priority
            || (Candidate.Entry.Priority == CurrentVictim.Entry.Priority && Candidate.Sequence < CurrentVictim.Sequence)) {
            VictimIdx = Index;
        }
    }
    return VictimIdx;
}

int32 FInputBufferQueue::FindBestMatchIndex(
    const FGameplayTagContainer& AllowedTags,
    double Now,
    EGameInputClockMode ClockMode
) const noexcept {
    int32 BestIndex = INDEX_NONE;
    for (int32 Index = 0; Index < Entries.Num(); ++Index) {
        const FBufferedSlot& Candidate = Entries[Index];
        if (Candidate.Entry.ClockMode != ClockMode || Candidate.Entry.ExpireTime <= Now) {
            continue;
        }
        if (!Candidate.Entry.ActionTag.MatchesAny(AllowedTags)) {
            continue;
        }
        if (BestIndex == INDEX_NONE) {
            BestIndex = Index;
            continue;
        }
        const FBufferedSlot& BestSlot = Entries[BestIndex];
        if (Candidate.Entry.Priority > BestSlot.Entry.Priority
            || (Candidate.Entry.Priority == BestSlot.Entry.Priority && Candidate.Sequence > BestSlot.Sequence)) {
            BestIndex = Index;
        }
    }
    return BestIndex;
}
