/**
 * @file FGameAssetLoadHandle.cpp
 * @brief FGameAssetLoadHandle 异步资产流式加载控制句柄实现
 */

#include "Loader/FGameAssetLoadHandle.h"

#include "Async/Async.h"
#include "Engine/StreamableManager.h"

namespace {

/**
 * @brief 确保在 GameThread 上安全执行流式句柄取消或释放操作（非主线程通过 AsyncTask 回投，不受全局取消纪元跳过）
 * @param InHandle 待处理的底层流式句柄
 * @param bCancelBeforeRelease true 执行 CancelHandle，false 执行 ReleaseHandle
 */
void ReleaseStreamableHandleSafely(TSharedPtr<FStreamableHandle> InHandle, bool bCancelBeforeRelease) {
    if (!InHandle.IsValid()) {
        return;
    }
    if (IsInGameThread()) {
        if (InHandle->IsActive()) {
            if (bCancelBeforeRelease) {
                InHandle->CancelHandle();
            } else {
                InHandle->ReleaseHandle();
            }
        }
        return;
    }
    AsyncTask(ENamedThreads::GameThread, [Handle = MoveTemp(InHandle), bCancelBeforeRelease]() mutable {
        if (Handle.IsValid() && Handle->IsActive()) {
            if (bCancelBeforeRelease) {
                Handle->CancelHandle();
            } else {
                Handle->ReleaseHandle();
            }
        }
    });
}

/**
 * @brief 非 GameThread 销毁或覆盖句柄时将底层 TSharedPtr 延后回投至主线程释放，避免触发非主线程析构断言
 * @param InHandle 待延后释放的底层流式句柄
 */
void DeferDestroyHandleIfOffGameThread(TSharedPtr<FStreamableHandle> InHandle) noexcept {
    if (!InHandle.IsValid() || IsInGameThread()) {
        return;
    }
    AsyncTask(ENamedThreads::GameThread, [Handle = MoveTemp(InHandle)]() mutable {
        Handle.Reset();
    });
}

}  // namespace

FGameAssetLoadHandle::FGameAssetLoadHandle(TSharedPtr<FStreamableHandle> InHandle) noexcept
    : StreamableHandle(MoveTemp(InHandle)) {
}

FGameAssetLoadHandle& FGameAssetLoadHandle::operator=(const FGameAssetLoadHandle& Other) {
    if (this != &Other) {
        TSharedPtr<FStreamableHandle> OldHandle = MoveTemp(StreamableHandle);
        StreamableHandle = Other.StreamableHandle;
        DeferDestroyHandleIfOffGameThread(MoveTemp(OldHandle));
    }
    return *this;
}

FGameAssetLoadHandle& FGameAssetLoadHandle::operator=(FGameAssetLoadHandle&& Other) noexcept {
    if (this != &Other) {
        TSharedPtr<FStreamableHandle> OldHandle = MoveTemp(StreamableHandle);
        StreamableHandle = MoveTemp(Other.StreamableHandle);
        DeferDestroyHandleIfOffGameThread(MoveTemp(OldHandle));
    }
    return *this;
}

FGameAssetLoadHandle::~FGameAssetLoadHandle() {
    DeferDestroyHandleIfOffGameThread(MoveTemp(StreamableHandle));
}

void FGameAssetLoadHandle::Cancel() {
    if (!StreamableHandle.IsValid()) {
        return;
    }
    if (IsInGameThread()) {
        if (StreamableHandle->IsActive()) {
            StreamableHandle->CancelHandle();
        }
        return;
    }
    ReleaseStreamableHandleSafely(StreamableHandle, true);
}

void FGameAssetLoadHandle::Reset() {
    if (!StreamableHandle.IsValid()) {
        return;
    }
    ReleaseStreamableHandleSafely(MoveTemp(StreamableHandle), false);
}

bool FGameAssetLoadHandle::IsValid() const noexcept {
    return StreamableHandle.IsValid() && StreamableHandle->IsActive();
}

bool FGameAssetLoadHandle::IsLoading() const {
    return StreamableHandle.IsValid() && StreamableHandle->IsLoadingInProgress();
}

bool FGameAssetLoadHandle::HasCompleted() const {
    return StreamableHandle.IsValid() && !StreamableHandle->WasCanceled() && StreamableHandle->HasLoadCompleted();
}

bool FGameAssetLoadHandle::HasError() const {
    return StreamableHandle.IsValid() && StreamableHandle->HasError();
}

bool FGameAssetLoadHandle::WasCanceled() const {
    return StreamableHandle.IsValid() && StreamableHandle->WasCanceled();
}

float FGameAssetLoadHandle::GetProgress() const {
    if (!StreamableHandle.IsValid() || !StreamableHandle->IsActive()) {
        return 0.0f;
    }
    if (StreamableHandle->HasLoadCompleted()) {
        return 1.0f;
    }
    return StreamableHandle->GetProgress();
}

UObject* FGameAssetLoadHandle::GetLoadedAsset() const {
    if (!StreamableHandle.IsValid() || !StreamableHandle->IsActive() || !StreamableHandle->HasLoadCompleted()) {
        return nullptr;
    }
    return ::GetValid(StreamableHandle->GetLoadedAsset());
}

void FGameAssetLoadHandle::ForEachLoadedAsset(TFunctionRef<void(UObject*)> Visitor) const {
    if (!StreamableHandle.IsValid() || !StreamableHandle->IsActive() || !StreamableHandle->HasLoadCompleted()) {
        return;
    }
    StreamableHandle->ForEachLoadedAsset([&Visitor](UObject* LoadedAsset) {
        if (UObject* ValidAsset = ::GetValid(LoadedAsset)) {
            Visitor(ValidAsset);
        }
    });
}

void FGameAssetLoadHandle::GetLoadedAssets(TArray<UObject*>& OutLoadedAssets) const {
    OutLoadedAssets.Reset();
    if (!StreamableHandle.IsValid() || !StreamableHandle->IsActive() || !StreamableHandle->HasLoadCompleted()) {
        return;
    }
    int32 LoadedCount = 0;
    int32 RequestedCount = 0;
    StreamableHandle->GetLoadedCount(LoadedCount, RequestedCount);
    OutLoadedAssets.Reserve(RequestedCount);
    ForEachLoadedAsset([&OutLoadedAssets](UObject* ValidAsset) {
        OutLoadedAssets.Add(ValidAsset);
    });
}
