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
    for (FBufferedInputEntry& Existing : Entries) {
        if (Existing.ActionTag == ActionTag) {
            Existing.Priority = Priority;
            Existing.EnqueueTime = Now;
            Existing.ExpireTime = NewExpireTime;
            Existing.ClockMode = ClockMode;
            Existing.ActionValue = Value;
            return true;
        }
    }

    if (Entries.Num() >= MaxCapacity) {
        const int32 VictimIdx = FindVictimIndex();
        if (VictimIdx == INDEX_NONE) {
            return false;
        }
        if (Priority < Entries[VictimIdx].Priority) {
            return false;
        }
        Entries.RemoveAtSwap(VictimIdx, EAllowShrinking::No);
    }

    FBufferedInputEntry NewEntry;
    NewEntry.ActionTag = ActionTag;
    NewEntry.Priority = Priority;
    NewEntry.EnqueueTime = Now;
    NewEntry.ExpireTime = NewExpireTime;
    NewEntry.ClockMode = ClockMode;
    NewEntry.ActionValue = Value;
    Entries.Add(MoveTemp(NewEntry));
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
        if (Entries[Index].ActionTag == ActionTag && Entries[Index].ClockMode == ClockMode) {
            OutEntry = Entries[Index];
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

    OutEntry = Entries[BestIndex];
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

    OutEntry = Entries[BestIndex];
    return true;
}

int32 FInputBufferQueue::PurgeExpired(double Now, EGameInputClockMode ClockMode) {
    if (!FMath::IsFinite(Now)) {
        return 0;
    }

    int32 RemovedCount = 0;
    for (int32 Index = Entries.Num() - 1; Index >= 0; --Index) {
        const FBufferedInputEntry& Entry = Entries[Index];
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
        if (Entries[Index].ActionTag == ActionTag) {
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
        const int32 VictimIdx = FindVictimIndex();
        if (VictimIdx == INDEX_NONE) {
            break;
        }
        Entries.RemoveAtSwap(VictimIdx, EAllowShrinking::No);
    }
}

int32 FInputBufferQueue::FindVictimIndex() const noexcept {
    if (Entries.Num() == 0) {
        return INDEX_NONE;
    }

    int32 VictimIdx = 0;
    for (int32 Index = 1; Index < Entries.Num(); ++Index) {
        const FBufferedInputEntry& Candidate = Entries[Index];
        const FBufferedInputEntry& CurrentVictim = Entries[VictimIdx];
        if (Candidate.Priority < CurrentVictim.Priority
            || (Candidate.Priority == CurrentVictim.Priority && Candidate.EnqueueTime < CurrentVictim.EnqueueTime)) {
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
        const FBufferedInputEntry& Candidate = Entries[Index];
        if (Candidate.ClockMode != ClockMode || Candidate.ExpireTime <= Now) {
            continue;
        }
        if (!Candidate.ActionTag.MatchesAny(AllowedTags)) {
            continue;
        }
        if (BestIndex == INDEX_NONE) {
            BestIndex = Index;
            continue;
        }
        const FBufferedInputEntry& BestEntry = Entries[BestIndex];
        if (Candidate.Priority > BestEntry.Priority
            || (Candidate.Priority == BestEntry.Priority && Candidate.EnqueueTime > BestEntry.EnqueueTime)) {
            BestIndex = Index;
        }
    }
    return BestIndex;
}
