/**
 * @file FInputContextToken.cpp
 * @brief IMC 租约与层屏障屏蔽 RAII 令牌实现
 */

#include "Context/FInputContextToken.h"

#include "System/UGameInputSubsystem.h"

FInputContextToken::FInputContextToken(UGameInputSubsystem* InSubsystem, FInputContextHandle InHandle) noexcept
    : SubsystemWeak(InSubsystem)
    , Handle(InHandle)
    , bReleased(!InHandle.IsValid() || InSubsystem == nullptr) {
}

FInputContextToken::FInputContextToken(FInputContextToken&& Other) noexcept {
    TakeOwnershipFrom(MoveTemp(Other));
}

FInputContextToken& FInputContextToken::operator=(FInputContextToken&& Other) noexcept {
    if (this != &Other) {
        Release();
        TakeOwnershipFrom(MoveTemp(Other));
    }
    return *this;
}

FInputContextToken::~FInputContextToken() {
    Release();
}

void FInputContextToken::Release() {
    if (bReleased) {
        return;
    }

    bReleased = true;
    const FInputContextHandle HandleToRelease = Handle;
    Handle.Reset();

    if (UGameInputSubsystem* Subsystem = SubsystemWeak.Get()) {
        Subsystem->ReleaseContextByHandle(HandleToRelease);
    }
    SubsystemWeak.Reset();
}

bool FInputContextToken::IsValid() const noexcept {
    if (bReleased || !Handle.IsValid()) {
        return false;
    }

    const UGameInputSubsystem* Subsystem = SubsystemWeak.Get();
    return Subsystem != nullptr && Subsystem->IsContextHandleActive(Handle);
}

void FInputContextToken::TakeOwnershipFrom(FInputContextToken&& Other) noexcept {
    SubsystemWeak = Other.SubsystemWeak;
    Handle = Other.Handle;
    bReleased = Other.bReleased;

    Other.SubsystemWeak.Reset();
    Other.Handle.Reset();
    Other.bReleased = true;
}

FInputLayerSuspendToken::FInputLayerSuspendToken(
    UGameInputSubsystem* InSubsystem,
    FInputLayerSuspendHandle InHandle
) noexcept
    : SubsystemWeak(InSubsystem)
    , Handle(InHandle)
    , bReleased(!InHandle.IsValid() || InSubsystem == nullptr) {
}

FInputLayerSuspendToken::FInputLayerSuspendToken(FInputLayerSuspendToken&& Other) noexcept {
    TakeOwnershipFrom(MoveTemp(Other));
}

FInputLayerSuspendToken& FInputLayerSuspendToken::operator=(FInputLayerSuspendToken&& Other) noexcept {
    if (this != &Other) {
        Release();
        TakeOwnershipFrom(MoveTemp(Other));
    }
    return *this;
}

FInputLayerSuspendToken::~FInputLayerSuspendToken() {
    Release();
}

void FInputLayerSuspendToken::Release() {
    if (bReleased) {
        return;
    }

    bReleased = true;
    const FInputLayerSuspendHandle HandleToRelease = Handle;
    Handle.Reset();

    if (UGameInputSubsystem* Subsystem = SubsystemWeak.Get()) {
        Subsystem->ReleaseLayerSuspendByHandle(HandleToRelease);
    }
    SubsystemWeak.Reset();
}

bool FInputLayerSuspendToken::IsValid() const noexcept {
    if (bReleased || !Handle.IsValid()) {
        return false;
    }

    const UGameInputSubsystem* Subsystem = SubsystemWeak.Get();
    return Subsystem != nullptr && Subsystem->IsLayerSuspendHandleActive(Handle);
}

void FInputLayerSuspendToken::TakeOwnershipFrom(FInputLayerSuspendToken&& Other) noexcept {
    SubsystemWeak = Other.SubsystemWeak;
    Handle = Other.Handle;
    bReleased = Other.bReleased;

    Other.SubsystemWeak.Reset();
    Other.Handle.Reset();
    Other.bReleased = true;
}
