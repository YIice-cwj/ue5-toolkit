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
        LastControllerWeak.Reset();
        bAppliedIgnoreMove = false;
        bAppliedIgnoreLook = false;
        return;
    }

    if (LastControllerWeak.Get() != PlayerController) {
        if (APlayerController* PreviousController = LastControllerWeak.Get()) {
            if (bAppliedIgnoreMove) {
                PreviousController->SetIgnoreMoveInput(false);
            }
            if (bAppliedIgnoreLook) {
                PreviousController->SetIgnoreLookInput(false);
            }
        }
        LastControllerWeak = PlayerController;
        bAppliedIgnoreMove = false;
        bAppliedIgnoreLook = false;
    }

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

void FPlayerControllerModeAdapter::Reset(bool bResetControllerIgnoreFlags) {
    if (bResetControllerIgnoreFlags) {
        if (APlayerController* PreviousController = LastControllerWeak.Get()) {
            if (bAppliedIgnoreMove) {
                PreviousController->SetIgnoreMoveInput(false);
            }
            if (bAppliedIgnoreLook) {
                PreviousController->SetIgnoreLookInput(false);
            }
        }
    }
    LastControllerWeak.Reset();
    bAppliedIgnoreMove = false;
    bAppliedIgnoreLook = false;
}
