/**
 * @file UGameInputConfig.cpp
 * @brief GameplayTag 与 UInputAction 静态映射配置资产实现
 */

#include "Asset/UGameInputConfig.h"

#include "InputAction.h"
#if WITH_EDITOR
#include "Misc/DataValidation.h"
#endif

const UInputAction* UGameInputConfig::FindActionByTag(const FGameplayTag& ActionTag) const {
    const FGameInputActionBindingEntry* Entry = FindEntryPtrByTag(ActionTag);
    return Entry != nullptr ? Entry->InputAction.Get() : nullptr;
}

bool UGameInputConfig::FindEntryByTag(
    const FGameplayTag& ActionTag,
    FGameInputActionBindingEntry& OutEntry
) const {
    if (const FGameInputActionBindingEntry* Entry = FindEntryPtrByTag(ActionTag)) {
        OutEntry = *Entry;
        return true;
    }
    return false;
}

const FGameInputActionBindingEntry* UGameInputConfig::FindEntryPtrByTag(const FGameplayTag& ActionTag) const {
    if (!ActionTag.IsValid()) {
        return nullptr;
    }

    for (const FGameInputActionBindingEntry& Entry : ActionEntries) {
        if (Entry.ActionTag == ActionTag) {
            return &Entry;
        }
    }
    return nullptr;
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

        if (Entry.BoundTriggerEventsMask == 0u && !Entry.bAutoBufferOnTrigger) {
            OutErrors.Add(FString::Printf(
                TEXT("Entry[%d]: BoundTriggerEventsMask is empty while bAutoBufferOnTrigger is disabled."),
                Index
            ));
        }

        if (Entry.bAutoBufferOnTrigger && Entry.DefaultBufferWindowSeconds <= 0.0f) {
            OutErrors.Add(FString::Printf(
                TEXT("Entry[%d]: DefaultBufferWindowSeconds must be positive when bAutoBufferOnTrigger is enabled."),
                Index
            ));
        }

        if (Entry.bAutoBufferOnTrigger && Entry.AutoBufferTriggerEvent == ETriggerEvent::None) {
            OutErrors.Add(FString::Printf(
                TEXT("Entry[%d]: AutoBufferTriggerEvent cannot be None when bAutoBufferOnTrigger is enabled."),
                Index
            ));
        }
    }

    return OutErrors.Num() == 0;
}

#if WITH_EDITOR
EDataValidationResult UGameInputConfig::IsDataValid(FDataValidationContext& Context) const {
    Super::IsDataValid(Context);

    TArray<FString> Errors;
    if (!ValidateConfig(Errors)) {
        for (const FString& Error : Errors) {
            Context.AddError(FText::FromString(Error));
        }
        return EDataValidationResult::Invalid;
    }

    return EDataValidationResult::Valid;
}
#endif
