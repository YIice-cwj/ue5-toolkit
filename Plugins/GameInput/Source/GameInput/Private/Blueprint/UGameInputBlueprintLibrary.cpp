/**
 * @file UGameInputBlueprintLibrary.cpp
 * @brief 面向蓝图的 GameInput 便捷函数库实现
 */

#include "Blueprint/UGameInputBlueprintLibrary.h"

#include "GameFramework/PlayerController.h"
#include "System/UGameInputSubsystem.h"

UGameInputSubsystem* UGameInputBlueprintLibrary::GetGameInputSubsystem(const APlayerController* PlayerController) {
    return UGameInputSubsystem::GetFromController(PlayerController);
}

FGameInputModeDesc UGameInputBlueprintLibrary::MakeGameOnlyModeDesc(int32 Priority, FName DebugOwnerName) {
    return FGameInputModeDesc::GameOnly(Priority, DebugOwnerName);
}

FGameInputModeDesc UGameInputBlueprintLibrary::MakeGameAndUIModeDesc(int32 Priority, FName DebugOwnerName) {
    return FGameInputModeDesc::GameAndUI(Priority, DebugOwnerName);
}

FGameInputModeDesc UGameInputBlueprintLibrary::MakeUIOnlyModeDesc(int32 Priority, FName DebugOwnerName) {
    return FGameInputModeDesc::UIOnly(Priority, DebugOwnerName);
}

FGameInputModeDesc UGameInputBlueprintLibrary::MakeCinematicModeDesc(int32 Priority, FName DebugOwnerName) {
    return FGameInputModeDesc::Cinematic(Priority, DebugOwnerName);
}

bool UGameInputBlueprintLibrary::IsBlueprintHandleValid(const FGameInputBlueprintHandle& Handle) {
    return Handle.IsValid();
}
