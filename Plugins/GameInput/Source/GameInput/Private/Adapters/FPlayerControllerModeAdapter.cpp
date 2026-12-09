/**
 * @file FPlayerControllerModeAdapter.cpp
 * @brief PlayerController 输入模式与光标下发私有适配器实现
 */

#include "Adapters/FPlayerControllerModeAdapter.h"

#include "GameFramework/PlayerController.h"

void FPlayerControllerModeAdapter::Apply(
    APlayerController* PlayerController,
    const FGameInputModeState& State,
    bool bIsPlayerZero,
    bool bEnforcePlayerZeroCursorOnly,
    bool& bOutCursorSuppressed
) {
    bOutCursorSuppressed = false;
    if (PlayerController == nullptr) {
        Reset();
        return;
    }

    if (LastControllerWeak.Get() != PlayerController) {
        Reset();
        LastControllerWeak = PlayerController;
    }

    const bool bNeedInputModeUpdate = !bHasAppliedInputMode
        || AppliedMode != State.Mode
        || bAppliedShowMouseCursor != State.bShowMouseCursor
        || AppliedMouseLockMode != State.MouseLockMode
        || bAppliedHideCursorDuringCapture != State.bHideCursorDuringCapture;

    if (bNeedInputModeUpdate) {
        switch (State.Mode) {
            case EGameInputMode::GameOnly: {
                FInputModeGameOnly InputMode;
                InputMode.SetConsumeCaptureMouseDown(!State.bShowMouseCursor);
                PlayerController->SetInputMode(InputMode);
                break;
            }
            case EGameInputMode::GameAndUI: {
                FInputModeGameAndUI InputMode;
                InputMode.SetLockMouseToViewportBehavior(State.MouseLockMode);
                InputMode.SetHideCursorDuringCapture(State.bHideCursorDuringCapture);
                PlayerController->SetInputMode(InputMode);
                break;
            }
            case EGameInputMode::UIOnly: {
                FInputModeUIOnly InputMode;
                InputMode.SetLockMouseToViewportBehavior(State.MouseLockMode);
                PlayerController->SetInputMode(InputMode);
                break;
            }
        }

        bHasAppliedInputMode = true;
        AppliedMode = State.Mode;
        bAppliedShowMouseCursor = State.bShowMouseCursor;
        AppliedMouseLockMode = State.MouseLockMode;
        bAppliedHideCursorDuringCapture = State.bHideCursorDuringCapture;
    }

    if (bEnforcePlayerZeroCursorOnly && !bIsPlayerZero) {
        if (State.bShowMouseCursor) {
            bOutCursorSuppressed = true;
        }
    } else {
        PlayerController->SetShowMouseCursor(State.bShowMouseCursor);
    }

    if (State.bIgnoreMoveInput != bAppliedIgnoreMove) {
        PlayerController->SetIgnoreMoveInput(State.bIgnoreMoveInput);
        bAppliedIgnoreMove = State.bIgnoreMoveInput;
    }

    if (State.bIgnoreLookInput != bAppliedIgnoreLook) {
        PlayerController->SetIgnoreLookInput(State.bIgnoreLookInput);
        bAppliedIgnoreLook = State.bIgnoreLookInput;
    }
}

void FPlayerControllerModeAdapter::Reset() {
    if (APlayerController* PreviousController = LastControllerWeak.Get()) {
        if (bAppliedIgnoreMove) {
            PreviousController->SetIgnoreMoveInput(false);
        }
        if (bAppliedIgnoreLook) {
            PreviousController->SetIgnoreLookInput(false);
        }
    }
    LastControllerWeak.Reset();
    bHasAppliedInputMode = false;
    bAppliedIgnoreMove = false;
    bAppliedIgnoreLook = false;
}
