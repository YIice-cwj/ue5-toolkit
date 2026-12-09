/**
 * @file FInputModeToken.cpp
 * @brief 输入模式与光标仲裁租约 RAII 令牌实现
 */

#include "Mode/FInputModeToken.h"

#include "System/UGameInputSubsystem.h"

FInputModeToken::FInputModeToken(UGameInputSubsystem* InSubsystem, FInputModeHandle InHandle) noexcept
    : SubsystemWeak(InSubsystem)
    , Handle(InHandle)
    , bReleased(!InHandle.IsValid() || InSubsystem == nullptr) {
}

FInputModeToken::FInputModeToken(FInputModeToken&& Other) noexcept {
    TakeOwnershipFrom(MoveTemp(Other));
}

FInputModeToken& FInputModeToken::operator=(FInputModeToken&& Other) noexcept {
    if (this != &Other) {
        Release();
        TakeOwnershipFrom(MoveTemp(Other));
    }
    return *this;
}

FInputModeToken::~FInputModeToken() {
    Release();
}

void FInputModeToken::Release() {
    if (bReleased) {
        return;
    }

    bReleased = true;
    const FInputModeHandle HandleToRelease = Handle;
    Handle.Reset();

    if (UGameInputSubsystem* Subsystem = SubsystemWeak.Get()) {
        Subsystem->ReleaseInputModeByHandle(HandleToRelease);
    }
    SubsystemWeak.Reset();
}

bool FInputModeToken::IsValid() const noexcept {
    if (bReleased || !Handle.IsValid()) {
        return false;
    }

    const UGameInputSubsystem* Subsystem = SubsystemWeak.Get();
    return Subsystem != nullptr && Subsystem->IsInputModeHandleActive(Handle);
}

void FInputModeToken::TakeOwnershipFrom(FInputModeToken&& Other) noexcept {
    SubsystemWeak = Other.SubsystemWeak;
    Handle = Other.Handle;
    bReleased = Other.bReleased;

    Other.SubsystemWeak.Reset();
    Other.Handle.Reset();
    Other.bReleased = true;
}
