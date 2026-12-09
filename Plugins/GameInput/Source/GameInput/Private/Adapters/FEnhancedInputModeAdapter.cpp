/**
 * @file FEnhancedInputModeAdapter.cpp
 * @brief EnhancedInput 输入模式标签同步私有适配器实现（含版本隔离）
 */

#include "Adapters/FEnhancedInputModeAdapter.h"

#include "EnhancedInputSubsystems.h"
#include "Runtime/Launch/Resources/Version.h"

bool FEnhancedInputModeAdapter::Apply(
    UEnhancedInputLocalPlayerSubsystem* EnhancedInputSubsystem,
    const FGameInputModeState& State
) {
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
    if (EnhancedInputSubsystem == nullptr) {
        LastAppliedTags.Reset();
        return false;
    }

    if (EnhancedInputSubsystem->GetPlayerInput() == nullptr) {
        LastAppliedTags.Reset();
        return !State.ModeTags.IsEmpty();
    }

    FGameplayTagContainer TagsToRemove;
    for (const FGameplayTag& OldTag : LastAppliedTags) {
        if (!State.ModeTags.HasTagExact(OldTag)) {
            TagsToRemove.AddTag(OldTag);
        }
    }

    FGameplayTagContainer TagsToAdd;
    for (const FGameplayTag& NewTag : State.ModeTags) {
        if (!LastAppliedTags.HasTagExact(NewTag)) {
            TagsToAdd.AddTag(NewTag);
        }
    }

    if (!TagsToRemove.IsEmpty()) {
        EnhancedInputSubsystem->RemoveTagsFromInputMode(TagsToRemove);
    }
    if (!TagsToAdd.IsEmpty()) {
        EnhancedInputSubsystem->AppendTagsToInputMode(TagsToAdd);
    }
    LastAppliedTags = State.ModeTags;
    return false;
#else
    (void)EnhancedInputSubsystem;
    LastAppliedTags = State.ModeTags;
    return false;
#endif
}

void FEnhancedInputModeAdapter::Reset(UEnhancedInputLocalPlayerSubsystem* EnhancedInputSubsystem) {
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
    if (EnhancedInputSubsystem != nullptr
        && EnhancedInputSubsystem->GetPlayerInput() != nullptr
        && !LastAppliedTags.IsEmpty()) {
        EnhancedInputSubsystem->RemoveTagsFromInputMode(LastAppliedTags);
    }
#else
    (void)EnhancedInputSubsystem;
#endif
    LastAppliedTags.Reset();
}
