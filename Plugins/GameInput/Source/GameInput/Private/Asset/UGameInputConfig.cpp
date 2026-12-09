/**
 * @file UGameInputConfig.cpp
 * @brief GameplayTag 与 UInputAction 静态映射配置资产实现
 */

#include "Asset/UGameInputConfig.h"

#include "InputAction.h"

const UInputAction* UGameInputConfig::FindActionByTag(const FGameplayTag& ActionTag) const {
    if (!ActionTag.IsValid()) {
        return nullptr;
    }

    for (const FGameInputActionBindingEntry& Entry : ActionEntries) {
        if (Entry.ActionTag == ActionTag) {
            return Entry.InputAction.Get();
        }
    }
    return nullptr;
}

bool UGameInputConfig::FindEntryByTag(
    const FGameplayTag& ActionTag,
    FGameInputActionBindingEntry& OutEntry
) const {
    if (!ActionTag.IsValid()) {
        return false;
    }

    for (const FGameInputActionBindingEntry& Entry : ActionEntries) {
        if (Entry.ActionTag == ActionTag) {
            OutEntry = Entry;
            return true;
        }
    }
    return false;
}

bool UGameInputConfig::ValidateConfig(TArray<FString>& OutErrors) const {
    OutErrors.Reset();
    TSet<FGameplayTag> SeenTags;

    for (int32 Index = 0; Index < ActionEntries.Num(); ++Index) {
        const FGameInputActionBindingEntry& Entry = ActionEntries[Index];
        if (!Entry.ActionTag.IsValid()) {
            OutErrors.Add(FString::Printf(TEXT("Entry[%d]: ActionTag is invalid."), Index));
        } else if (SeenTags.Contains(Entry.ActionTag)) {
            OutErrors.Add(FString::Printf(
                TEXT("Entry[%d]: Duplicate ActionTag '%s'."),
                Index,
                *Entry.ActionTag.ToString()
            ));
        } else {
            SeenTags.Add(Entry.ActionTag);
        }

        if (!IsValid(Entry.InputAction)) {
            OutErrors.Add(FString::Printf(TEXT("Entry[%d]: InputAction is null."), Index));
        }

        if (Entry.bAutoBufferOnTrigger && Entry.DefaultBufferWindowSeconds <= 0.0f) {
            OutErrors.Add(FString::Printf(
                TEXT("Entry[%d]: DefaultBufferWindowSeconds must be positive when bAutoBufferOnTrigger is enabled."),
                Index
            ));
        }
    }

    return OutErrors.Num() == 0;
}
