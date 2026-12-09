/**
 * @file FInputContextEngineSync.cpp
 * @brief IMC 资产槽位表管理与 EnhancedInput 引擎差量同步私有协调器实现
 */

#include "Context/FInputContextEngineSync.h"

#include "Context/FInputContextStack.h"
#include "EnhancedInputSubsystems.h"
#include "InputMappingContext.h"

uint32 FInputContextEngineSync::RegisterOrFindKey(
    TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
    UInputMappingContext* Context
) {
    for (int32 Index = 0; Index < AssetTable.Num(); ++Index) {
        if (AssetTable[Index] == Context) {
            return static_cast<uint32>(Index + 1);
        }
    }

    if (FreeIndices.Num() > 0) {
        const uint32 ReuseIndex = FreeIndices.Pop(EAllowShrinking::No);
        AssetTable[static_cast<int32>(ReuseIndex)] = Context;
        return ReuseIndex + 1u;
    }

    const int32 NewIndex = AssetTable.Add(Context);
    return static_cast<uint32>(NewIndex + 1);
}

void FInputContextEngineSync::ReleaseUnusedSlot(
    TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
    const FInputContextStack& Stack,
    uint32 ContextKey
) {
    const int32 AssetIndex = static_cast<int32>(ContextKey) - 1;
    check(AssetTable.IsValidIndex(AssetIndex));
    if (Stack.GetContextKeyLeaseCount(ContextKey) == 0 && !AppliedContextPriorities.Contains(ContextKey)) {
        AssetTable[AssetIndex] = nullptr;
        FreeIndices.Add(static_cast<uint32>(AssetIndex));
    }
}

void FInputContextEngineSync::ReleaseAllUnusedSlots(
    TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
    const FInputContextStack& Stack
) {
    for (int32 Index = 0; Index < AssetTable.Num(); ++Index) {
        if (AssetTable[Index] != nullptr) {
            ReleaseUnusedSlot(AssetTable, Stack, static_cast<uint32>(Index + 1));
        }
    }
}

bool FInputContextEngineSync::SyncToEngine(
    const TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
    const FInputContextStack& Stack,
    UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub,
    bool bIgnorePressedKeys
) {
    if (EnhancedInputSub == nullptr) {
        return false;
    }

    if (EnhancedInputSub->GetPlayerInput() == nullptr) {
        return Stack.GetActiveLeaseCount() > 0;
    }

    const TArray<FInputContextEffectiveEntry> EffectiveSet = Stack.BuildEffectiveSet();
    TArray<TPair<uint32, int32>, TInlineAllocator<16>> DesiredPriorities;
    DesiredPriorities.Reserve(EffectiveSet.Num());
    for (const FInputContextEffectiveEntry& Entry : EffectiveSet) {
        if (!Entry.bSuspended) {
            DesiredPriorities.Emplace(Entry.ContextKey, Entry.EffectivePriority);
        }
    }

    auto FindDesiredPriority = [&DesiredPriorities](uint32 Key) -> const int32* {
        for (const TPair<uint32, int32>& Pair : DesiredPriorities) {
            if (Pair.Key == Key) {
                return &Pair.Value;
            }
        }
        return nullptr;
    };

    FModifyContextOptions ModifyOptions;
    ModifyOptions.bIgnoreAllPressedKeysUntilRelease = bIgnorePressedKeys;

    FModifyContextOptions ReprioritizeOptions;
    ReprioritizeOptions.bIgnoreAllPressedKeysUntilRelease = false;

    TArray<uint32, TInlineAllocator<16>> KeysToRemove;
    TArray<TPair<uint32, int32>, TInlineAllocator<16>> KeysToReprioritize;
    for (const TPair<uint32, int32>& AppliedPair : AppliedContextPriorities) {
        const int32* DesiredPriority = FindDesiredPriority(AppliedPair.Key);
        if (DesiredPriority == nullptr) {
            KeysToRemove.Add(AppliedPair.Key);
        } else if (*DesiredPriority != AppliedPair.Value) {
            KeysToReprioritize.Emplace(AppliedPair.Key, *DesiredPriority);
        }
    }

    for (const uint32 KeyToRemove : KeysToRemove) {
        if (UInputMappingContext* Asset = ResolveValidAsset(AssetTable, KeyToRemove)) {
            EnhancedInputSub->RemoveMappingContext(Asset, ModifyOptions);
        }
        AppliedContextPriorities.Remove(KeyToRemove);
    }

    for (const TPair<uint32, int32>& ReprioritizePair : KeysToReprioritize) {
        if (UInputMappingContext* Asset = ResolveValidAsset(AssetTable, ReprioritizePair.Key)) {
            EnhancedInputSub->RemoveMappingContext(Asset, ReprioritizeOptions);
            EnhancedInputSub->AddMappingContext(Asset, ReprioritizePair.Value, ReprioritizeOptions);
            AppliedContextPriorities.Add(ReprioritizePair.Key, ReprioritizePair.Value);
        }
    }

    for (const TPair<uint32, int32>& DesiredPair : DesiredPriorities) {
        if (AppliedContextPriorities.Contains(DesiredPair.Key)) {
            continue;
        }
        if (UInputMappingContext* Asset = ResolveValidAsset(AssetTable, DesiredPair.Key)) {
            EnhancedInputSub->AddMappingContext(Asset, DesiredPair.Value, ModifyOptions);
            AppliedContextPriorities.Add(DesiredPair.Key, DesiredPair.Value);
        }
    }

    return false;
}

void FInputContextEngineSync::RemoveAllApplied(
    const TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
    UEnhancedInputLocalPlayerSubsystem* EnhancedInputSub,
    bool bIgnorePressedKeys
) const {
    if (EnhancedInputSub == nullptr) {
        return;
    }

    FModifyContextOptions ModifyOptions;
    ModifyOptions.bIgnoreAllPressedKeysUntilRelease = bIgnorePressedKeys;
    for (const TPair<uint32, int32>& Pair : AppliedContextPriorities) {
        if (UInputMappingContext* Asset = ResolveValidAsset(AssetTable, Pair.Key)) {
            EnhancedInputSub->RemoveMappingContext(Asset, ModifyOptions);
        }
    }
}

void FInputContextEngineSync::Reset() {
    AppliedContextPriorities.Reset();
    FreeIndices.Reset();
}

UInputMappingContext* FInputContextEngineSync::ResolveValidAsset(
    const TArray<TObjectPtr<UInputMappingContext>>& AssetTable,
    uint32 ContextKey
) {
    const int32 AssetIndex = static_cast<int32>(ContextKey) - 1;
    UInputMappingContext* Asset = AssetTable.IsValidIndex(AssetIndex) ? AssetTable[AssetIndex].Get() : nullptr;
    return IsValid(Asset) ? Asset : nullptr;
}
