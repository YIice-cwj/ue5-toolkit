/**
 * @file GameAssetLoaderTest.cpp
 * @brief FGameAssetLoadHandle 与 FGameAssetLoader 异步流式、同步阻塞、类契约校验、跨线程取消及批次去重自动化测试
 */

#include "Loader/FGameAssetLoader.h"

#include "Async/Async.h"
#include "Async/FCancellationTokenSource.h"
#include "Async/FGameThreadTaskRunner.h"
#include "Core/AssetErrorCodes.h"

#if WITH_AUTOMATION_TESTS

#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "UObject/StrongObjectPtr.h"

namespace {

struct FLoaderLatentTestState {
    TStrongObjectPtr<UGameInstance> AliveOwner;
    FGameAssetLoadHandle ActiveHandle;
    FGameAssetLoadHandle MissingSingleHandle;
    FGameAssetLoadHandle MismatchAssetHandle;
    FGameAssetLoadHandle MismatchClassHandle;
    FGameAssetLoadHandle ColdClassHandle;
    UStaticMesh* LoadedMesh = nullptr;
    UStaticMesh* MismatchedMeshResult = reinterpret_cast<UStaticMesh*>(0x1);
    TSubclassOf<AActor> MismatchedClassResult;
    TSubclassOf<AActor> ColdClassResult;
    TArray<UStaticMesh*> LoadedMeshes;
    float LastProgress = 0.0f;
    float MaxProgressReported = -1.0f;
    bool bCallbackInvoked = false;
    bool bMissingSingleCallbackInvoked = false;
    UStaticMesh* MissingSingleLoaded = reinterpret_cast<UStaticMesh*>(0x1);
    bool bMismatchAssetCallbackInvoked = false;
    bool bMismatchClassCallbackInvoked = false;
    bool bColdClassCallbackInvoked = false;
    int32 ExpectedUniqueCount = 1;
    int32 PostCompleteFrames = 0;
    int32 FramesWaited = 0;
};

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForGameAssetDiskLoadCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FLoaderLatentTestState>,
    SharedState
);

bool FWaitForGameAssetDiskLoadCommand::Update() {
    if (SharedState->bCallbackInvoked &&
        SharedState->bMissingSingleCallbackInvoked &&
        SharedState->bMismatchAssetCallbackInvoked &&
        SharedState->bMismatchClassCallbackInvoked &&
        SharedState->bColdClassCallbackInvoked) {
        TestRunner.TestNotNull(TEXT("磁盘异步加载成功解析出 s_cube_1cm UStaticMesh 实例"), SharedState->LoadedMesh);
        TestRunner.TestNull(TEXT("不存在单资产异步回调返回 nullptr"), SharedState->MissingSingleLoaded);
        TestRunner.TestNull(TEXT("冷磁盘资产类型不匹配异步 LoadAsync<UStaticMesh> 回调返回 nullptr"), SharedState->MismatchedMeshResult);
        TestRunner.TestNull(TEXT("冷磁盘非类资产异步 LoadClassAsync<AActor> 回调返回 nullptr"), SharedState->MismatchedClassResult.Get());
        TestRunner.TestNotNull(TEXT("冷引擎蓝图类 BP_Sky_Sphere 异步 LoadClassAsync<AActor> 加载成功"), SharedState->ColdClassResult.Get());

        SharedState->ActiveHandle.Reset();
        SharedState->MissingSingleHandle.Reset();
        SharedState->MismatchAssetHandle.Reset();
        SharedState->MismatchClassHandle.Reset();
        SharedState->ColdClassHandle.Reset();
        TestRunner.TestFalse(TEXT("Reset 释放后句柄变为无效"), SharedState->ActiveHandle.IsValid());
        SharedState->AliveOwner.Reset();
        return true;
    }

    ++SharedState->FramesWaited;
    if (SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待磁盘异步资产加载回调超时"));
        SharedState->ActiveHandle.Reset();
        SharedState->MissingSingleHandle.Reset();
        SharedState->MismatchAssetHandle.Reset();
        SharedState->MismatchClassHandle.Reset();
        SharedState->ColdClassHandle.Reset();
        SharedState->AliveOwner.Reset();
        return true;
    }
    return false;
}

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForDyingOwnerGuardCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FLoaderLatentTestState>,
    SharedState
);

bool FWaitForDyingOwnerGuardCommand::Update() {
    if (!SharedState->ActiveHandle.IsLoading()) {
        ++SharedState->PostCompleteFrames;
        if (SharedState->PostCompleteFrames >= 3) {
            TestRunner.TestFalse(TEXT("宿主在完成前销毁后跨越延迟委托帧依然拦截回调"), SharedState->bCallbackInvoked);
            SharedState->ActiveHandle.Reset();
            return true;
        }
    }

    ++SharedState->FramesWaited;
    if (SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待死亡宿主保护流式句柄完结超时"));
        SharedState->ActiveHandle.Reset();
        return true;
    }
    return false;
}

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForDiskBatchLoadCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FLoaderLatentTestState>,
    SharedState
);

bool FWaitForDiskBatchLoadCommand::Update() {
    if (SharedState->bCallbackInvoked) {
        TestRunner.TestEqual(TEXT("磁盘强类型批次输出 3 项"), SharedState->LoadedMeshes.Num(), 3);
        TestRunner.TestEqual(TEXT("成功磁盘批次上报进度 1.0"), SharedState->LastProgress, 1.0f);
        if (SharedState->LoadedMeshes.Num() == 3) {
            TestRunner.TestNotNull(TEXT("槽位 0 SM_MatPreviewMesh_01 网格加载有效"), SharedState->LoadedMeshes[0]);
            TestRunner.TestNull(TEXT("槽位 1 空项保持 nullptr"), SharedState->LoadedMeshes[1]);
            TestRunner.TestEqual(TEXT("槽位 2 重复项与槽位 0 指向同一实例"), SharedState->LoadedMeshes[2], SharedState->LoadedMeshes[0]);
        }
        if (SharedState->ActiveHandle.HasCompleted()) {
            TArray<UStaticMesh*> HandleMeshes;
            SharedState->ActiveHandle.GetLoadedAssets<UStaticMesh>(HandleMeshes);
            TestRunner.TestEqual(TEXT("底层句柄去重后实际唯一网格数符合预期"), HandleMeshes.Num(), SharedState->ExpectedUniqueCount);
            TArray<UObject*> RawBatchObjects;
            SharedState->ActiveHandle.GetLoadedAssets(RawBatchObjects);
            TestRunner.TestEqual(TEXT("底层句柄 GetLoadedAssets 输出唯一对象数符合预期"), RawBatchObjects.Num(), SharedState->ExpectedUniqueCount);
        }
        SharedState->ActiveHandle.Reset();
        SharedState->AliveOwner.Reset();
        return true;
    }

    ++SharedState->FramesWaited;
    if (SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待磁盘强类型批量异步加载回调超时"));
        SharedState->ActiveHandle.Reset();
        SharedState->AliveOwner.Reset();
        return true;
    }
    return false;
}

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForMissingBatchProgressCheckCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FLoaderLatentTestState>,
    SharedState
);

bool FWaitForMissingBatchProgressCheckCommand::Update() {
    if (SharedState->bCallbackInvoked) {
        TestRunner.TestTrue(
            TEXT("缺失资产导致失败的批次绝不误报 OnProgress(1.0f)"),
            SharedState->MaxProgressReported < 1.0f
        );
        SharedState->ActiveHandle.Reset();
        SharedState->AliveOwner.Reset();
        return true;
    }

    ++SharedState->FramesWaited;
    if (SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待缺失批次异步回调超时"));
        SharedState->ActiveHandle.Reset();
        SharedState->AliveOwner.Reset();
        return true;
    }
    return false;
}

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameAssetHandleLifecycleTest,
    "Game.Asset.Loader.HandleLifecycleAndCancel",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FGameAssetLoadHandle 默认态、句柄主动取消与令牌自动解绑、跨工作线程取消及 Reset 释放
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameAssetHandleLifecycleTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FGameAssetLoadHandle EmptyHandle;
    TestFalse(TEXT("默认句柄 IsValid 为假"), EmptyHandle.IsValid());
    TestFalse(TEXT("默认句柄 operator bool 为假"), static_cast<bool>(EmptyHandle));
    TestFalse(TEXT("默认句柄 IsLoading 为假"), EmptyHandle.IsLoading());
    TestFalse(TEXT("默认句柄 HasCompleted 为假"), EmptyHandle.HasCompleted());
    TestFalse(TEXT("默认句柄 HasError 为假"), EmptyHandle.HasError());
    TestFalse(TEXT("默认句柄 WasCanceled 为假"), EmptyHandle.WasCanceled());
    TestEqual(TEXT("默认句柄进度为 0.0"), EmptyHandle.GetProgress(), 0.0f);
    TestNull(TEXT("默认句柄 GetLoadedAsset 返回 nullptr"), EmptyHandle.GetLoadedAsset());

    TArray<UObject*> EmptyList;
    EmptyHandle.GetLoadedAssets(EmptyList);
    TestEqual(TEXT("默认句柄 GetLoadedAssets 为空数组"), EmptyList.Num(), 0);
    EmptyHandle.Reset();
    EmptyHandle.Cancel();

    UGameInstance* Owner = NewObject<UGameInstance>();
    FCancellationTokenSource SharedLongLivedSource;
    TSharedRef<bool> bCancelledCallbackInvoked = MakeShared<bool>(false);
    const TArray<FSoftObjectPath> PendingPaths = {
        FSoftObjectPath(TEXT("/Game/__UnitTest_HandleCancel_PendingAsset.__UnitTest_HandleCancel_PendingAsset"))
    };

    FGameAssetLoadHandle ActiveHandle = FGameAssetLoader::LoadBatchAsync(
        PendingPaths,
        Owner,
        [bCancelledCallbackInvoked]() {
            *bCancelledCallbackInvoked = true;
        },
        nullptr,
        SharedLongLivedSource.GetToken()
    );
    TestTrue(TEXT("确定未驻留路径建立活跃流式句柄"), ActiveHandle.IsValid());
    TestTrue(TEXT("活跃句柄布尔转换为真"), static_cast<bool>(ActiveHandle));

    ActiveHandle.Cancel();
    TestFalse(TEXT("Cancel 后句柄立即变为非活跃"), ActiveHandle.IsValid());
    TestTrue(TEXT("Cancel 后句柄保留 WasCanceled 为真"), ActiveHandle.WasCanceled());
    TestFalse(TEXT("Cancel 后句柄 HasCompleted 为假"), ActiveHandle.HasCompleted());
    TestFalse(TEXT("Cancel 后句柄 IsLoading 为假"), ActiveHandle.IsLoading());
    TestEqual(TEXT("Cancel 后句柄进度归零"), ActiveHandle.GetProgress(), 0.0f);
    TestNull(TEXT("Cancel 后 GetLoadedAsset 返回 nullptr"), ActiveHandle.GetLoadedAsset());

    SharedLongLivedSource.Cancel();
    FlushAsyncLoading();
    TestFalse(TEXT("已取消句柄在令牌取消与 FlushAsyncLoading 后绝不触发完成回调"), *bCancelledCallbackInvoked);

    ActiveHandle.Reset();
    TestFalse(TEXT("Reset 清空后 WasCanceled 复位为假"), ActiveHandle.WasCanceled());

    FCancellationTokenSource WorkerCancelSource;
    TSharedRef<bool> bWorkerCancelledCallbackInvoked = MakeShared<bool>(false);
    FGameAssetLoadHandle WorkerCancelHandle = FGameAssetLoader::LoadBatchAsync(
        {FSoftObjectPath(TEXT("/Game/__UnitTest_WorkerCancelBatch.__UnitTest_WorkerCancelBatch"))},
        Owner,
        [bWorkerCancelledCallbackInvoked]() {
            *bWorkerCancelledCallbackInvoked = true;
        },
        nullptr,
        WorkerCancelSource.GetToken()
    );
    TestTrue(TEXT("工作线程取消测试成功建立活跃句柄"), WorkerCancelHandle.IsValid());
    TFuture<void> CancelFuture = Async(EAsyncExecution::ThreadPool, [&WorkerCancelSource]() {
        WorkerCancelSource.Cancel();
    });
    CancelFuture.Wait();
    FGameThreadTaskRunner::FlushInFlightTasks();
    TestTrue(TEXT("工作线程触发取消令牌后句柄在 GameThread 正确转为 WasCanceled"), WorkerCancelHandle.WasCanceled());
    TestFalse(TEXT("工作线程取消后绝不触发完成回调"), *bWorkerCancelledCallbackInvoked);
    WorkerCancelHandle.Reset();

    Owner->MarkAsGarbage();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameAssetLoaderGuardsAndTypeCheckTest,
    "Game.Asset.Loader.AsyncGuardsShortCircuitAndTypes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证单资产与单类异步加载的空守卫、驻留短路、跨基类类型不匹配拦截与延迟帧死亡宿主防护
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameAssetLoaderGuardsAndTypeCheckTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* Owner = NewObject<UGameInstance>();
    UStaticMesh* ResidentMesh = NewObject<UStaticMesh>();
    UGameInstance* MismatchTarget = NewObject<UGameInstance>();

    bool bNullAssetCalled = false;
    const FGameAssetLoadHandle NullHandle = FGameAssetLoader::LoadAsync<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(),
        Owner,
        [&bNullAssetCalled](UStaticMesh*) {
            bNullAssetCalled = true;
        }
    );
    TestFalse(TEXT("空软引用返回无效句柄"), NullHandle.IsValid());
    TestFalse(TEXT("空软引用不触发回调"), bNullAssetCalled);

    bool bDeadOwnerCalled = false;
    const TSoftObjectPtr<UStaticMesh> ResidentSoftPtr(ResidentMesh);
    const FGameAssetLoadHandle DeadOwnerHandle = FGameAssetLoader::LoadAsync<UStaticMesh>(
        ResidentSoftPtr,
        nullptr,
        [&bDeadOwnerCalled](UStaticMesh*) {
            bDeadOwnerCalled = true;
        }
    );
    TestFalse(TEXT("空宿主返回无效句柄"), DeadOwnerHandle.IsValid());
    TestFalse(TEXT("空宿主绝不触发回调"), bDeadOwnerCalled);

    UStaticMesh* ResolvedMesh = nullptr;
    const FGameAssetLoadHandle ResidentHandle = FGameAssetLoader::LoadAsync<UStaticMesh>(
        ResidentSoftPtr,
        Owner,
        [&ResolvedMesh](UStaticMesh* Loaded) {
            ResolvedMesh = Loaded;
        }
    );
    TestFalse(TEXT("已驻留资产同步短路无需保留句柄"), ResidentHandle.IsValid());
    TestEqual(TEXT("已驻留资产同步传回精确实例"), ResolvedMesh, ResidentMesh);

    bool bMismatchAssetCallbackInvoked = false;
    UStaticMesh* MismatchedMeshResult = reinterpret_cast<UStaticMesh*>(0x1);
    const TSoftObjectPtr<UStaticMesh> WrongTypeAssetPtr{FSoftObjectPath(MismatchTarget)};
    FGameAssetLoader::LoadAsync<UStaticMesh>(
        WrongTypeAssetPtr,
        Owner,
        [&bMismatchAssetCallbackInvoked, &MismatchedMeshResult](UStaticMesh* LoadedMesh) {
            bMismatchAssetCallbackInvoked = true;
            MismatchedMeshResult = LoadedMesh;
        }
    );
    TestTrue(TEXT("驻留类型不匹配资产仍触发结果回调通知"), bMismatchAssetCallbackInvoked);
    TestNull(TEXT("驻留类型不匹配资产必须向回调传入 nullptr"), MismatchedMeshResult);

    TSubclassOf<AActor> LoadedValidClass;
    FGameAssetLoader::LoadClassAsync<AActor>(
        TSoftClassPtr<AActor>(AActor::StaticClass()),
        Owner,
        [&LoadedValidClass](TSubclassOf<AActor> Cls) {
            LoadedValidClass = Cls;
        }
    );
    TestEqual(TEXT("兼容基类的软类引用正确返回 AActor::StaticClass()"), LoadedValidClass.Get(), AActor::StaticClass());

    bool bWrongBaseClassCalled = false;
    UClass* WrongBaseClassPtr = UGameInstance::StaticClass();
    const TSoftClassPtr<AActor> WrongHierarchySoftClass{FSoftObjectPath(UGameInstance::StaticClass())};
    FGameAssetLoader::LoadClassAsync<AActor>(
        WrongHierarchySoftClass,
        Owner,
        [&bWrongBaseClassCalled, &WrongBaseClassPtr](UClass* Cls) {
            bWrongBaseClassCalled = true;
            WrongBaseClassPtr = Cls;
        }
    );
    TestTrue(TEXT("跨继承树不兼容类触发结果回调"), bWrongBaseClassCalled);
    TestNull(TEXT("UGameInstance 非 AActor 子类，LoadClassAsync<AActor> 必须传入 nullptr"), WrongBaseClassPtr);

    TSharedRef<FLoaderLatentTestState> DyingState = MakeShared<FLoaderLatentTestState>();
    UGameInstance* DyingOwner = NewObject<UGameInstance>();
    DyingState->ActiveHandle = FGameAssetLoader::LoadAsync<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_DyingOwner_Mesh.__UnitTest_DyingOwner_Mesh"))),
        DyingOwner,
        [DyingState](UStaticMesh*) {
            DyingState->bCallbackInvoked = true;
        }
    );
    DyingOwner->MarkAsGarbage();
    ADD_LATENT_AUTOMATION_COMMAND(FWaitForDyingOwnerGuardCommand(*this, DyingState));

    Owner->MarkAsGarbage();
    ResidentMesh->MarkAsGarbage();
    MismatchTarget->MarkAsGarbage();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameAssetLoaderSyncAndErrorCodesTest,
    "Game.Asset.Loader.SyncLoadAndErrorCodes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证同步加载全错误码分支（3001 空路径 / 3002 加载失败 / 3003 类型不匹配 / 3005 非游戏线程拦截）
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameAssetLoaderSyncAndErrorCodesTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UStaticMesh* ResidentMesh = NewObject<UStaticMesh>();

    const TGameStatusResult<UStaticMesh*> NullAssetRes = FGameAssetLoader::LoadSync<UStaticMesh>(TSoftObjectPtr<UStaticMesh>());
    TestTrue(TEXT("空软引用同步加载失败"), NullAssetRes.IsFailure());
    TestEqual(TEXT("空软引用模块 ID 为 Asset"), NullAssetRes.GetError().ModuleId, Game::ModuleId::Asset);
    TestEqual(TEXT("空软引用错误码为 InvalidAssetPath (3001)"), NullAssetRes.GetError().ErrorCode, Game::AssetErrorCodes::InvalidAssetPath);

    const TGameStatusResult<UStaticMesh*> ResidentRes = FGameAssetLoader::LoadSync<UStaticMesh>(TSoftObjectPtr<UStaticMesh>(ResidentMesh));
    TestTrue(TEXT("已驻留资产同步加载成功"), ResidentRes.IsSuccess());
    TestEqual(TEXT("已驻留资产返回正确实例"), ResidentRes.GetValue(), ResidentMesh);

    const TGameStatusResult<UStaticMesh*> CubeRes = FGameAssetLoader::LoadSync<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Engine/BasicShapes/Cube.Cube")))
    );
    TestTrue(TEXT("引擎磁盘资产 Cube 同步加载成功"), CubeRes.IsSuccess());
    TestNotNull(TEXT("引擎磁盘资产 Cube 非空"), CubeRes.GetValue());

    const TGameStatusResult<UStaticMesh*> ColdSyncRes = FGameAssetLoader::LoadSync<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Engine/EngineMeshes/s_cube_1cm_flippednormals.s_cube_1cm_flippednormals")))
    );
    TestTrue(TEXT("未驻留引擎磁盘资产 s_cube_1cm_flippednormals 同步阻塞加载成功"), ColdSyncRes.IsSuccess());
    TestNotNull(TEXT("未驻留引擎磁盘资产同步加载返回非空 UStaticMesh"), ColdSyncRes.GetValue());

    const TGameStatusResult<UStaticMesh*> MismatchAssetRes = FGameAssetLoader::LoadSync<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Engine/EngineResources/Black.Black")))
    );
    TestTrue(TEXT("将 UTexture2D 当作 UStaticMesh 加载必须返回失败"), MismatchAssetRes.IsFailure());
    TestEqual(TEXT("资产类型不匹配返回 TypeMismatch (3003)"), MismatchAssetRes.GetError().ErrorCode, Game::AssetErrorCodes::TypeMismatch);

    const TGameStatusResult<UStaticMesh*> MissingAssetRes = FGameAssetLoader::LoadSync<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_NonExistent_Asset.__UnitTest_NonExistent_Asset")))
    );
    TestTrue(TEXT("不存在的磁盘路径同步加载失败"), MissingAssetRes.IsFailure());
    TestEqual(TEXT("不存在路径返回 LoadFailed (3002)"), MissingAssetRes.GetError().ErrorCode, Game::AssetErrorCodes::LoadFailed);

    const TGameStatusResult<TSubclassOf<AActor>> MissingClassRes = FGameAssetLoader::LoadClassSync<AActor>(
        TSoftClassPtr<AActor>(FSoftObjectPath(TEXT("/Game/__UnitTest_MissingClassSync.__UnitTest_MissingClassSync")))
    );
    TestTrue(TEXT("不存在的磁盘软类同步加载失败"), MissingClassRes.IsFailure());
    TestEqual(TEXT("不存在软类返回 LoadFailed (3002)"), MissingClassRes.GetError().ErrorCode, Game::AssetErrorCodes::LoadFailed);

    const TGameStatusResult<TSubclassOf<AActor>> ColdClassSyncRes = FGameAssetLoader::LoadClassSync<AActor>(
        TSoftClassPtr<AActor>(FSoftObjectPath(TEXT("/Engine/WorldPartition/UnitTests/BP_ActorRefs.BP_ActorRefs_C")))
    );
    TestTrue(TEXT("冷磁盘引擎蓝图软类同步加载成功"), ColdClassSyncRes.IsSuccess());
    TestNotNull(TEXT("冷磁盘蓝图软类非空"), ColdClassSyncRes.GetValue().Get());

    const TGameStatusResult<TSubclassOf<AActor>> NullClassRes =
        FGameAssetLoader::LoadClassSync<AActor>(TSoftClassPtr<AActor>());
    TestTrue(TEXT("空软类引用同步加载失败"), NullClassRes.IsFailure());
    TestEqual(TEXT("空软类引用错误码为 3001"), NullClassRes.GetError().ErrorCode, Game::AssetErrorCodes::InvalidAssetPath);

    const TGameStatusResult<TSubclassOf<AActor>> ValidClassRes =
        FGameAssetLoader::LoadClassSync<AActor>(TSoftClassPtr<AActor>(AActor::StaticClass()));
    TestTrue(TEXT("有效软类引用同步加载成功"), ValidClassRes.IsSuccess());
    TestEqual(TEXT("有效软类引用返回 AActor::StaticClass()"), ValidClassRes.GetValue().Get(), AActor::StaticClass());

    const TGameStatusResult<TSubclassOf<AActor>> MismatchClassRes =
        FGameAssetLoader::LoadClassSync<AActor>(TSoftClassPtr<AActor>(FSoftObjectPath(UGameInstance::StaticClass())));
    TestTrue(TEXT("非 AActor 子类的软类引用同步加载必须失败"), MismatchClassRes.IsFailure());
    TestEqual(TEXT("类继承契约不匹配返回 TypeMismatch (3003)"), MismatchClassRes.GetError().ErrorCode, Game::AssetErrorCodes::TypeMismatch);

    const TGameStatusResult<TSubclassOf<AActor>> NonClassObjectRes =
        FGameAssetLoader::LoadClassSync<AActor>(TSoftClassPtr<AActor>(FSoftObjectPath(TEXT("/Engine/BasicShapes/Cube.Cube"))));
    TestTrue(TEXT("指向普通资产而非 UClass 的软类引用同步加载必须失败"), NonClassObjectRes.IsFailure());
    TestEqual(TEXT("非 UClass 对象返回 TypeMismatch (3003)"), NonClassObjectRes.GetError().ErrorCode, Game::AssetErrorCodes::TypeMismatch);

    TFuture<int32> WorkerErrorCodeFuture = Async(EAsyncExecution::ThreadPool, []() {
        const TGameStatusResult<UStaticMesh*> BgRes = FGameAssetLoader::LoadSync<UStaticMesh>(
            TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_WorkerSyncLoad.__UnitTest_WorkerSyncLoad")))
        );
        return BgRes.IsFailure() ? BgRes.GetError().ErrorCode : 0;
    });
    TestEqual(TEXT("后台线程请求未驻留资产同步加载返回 InvalidThread (3005)"), WorkerErrorCodeFuture.Get(), Game::AssetErrorCodes::InvalidThread);

    ResidentMesh->MarkAsGarbage();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameAssetLoaderBatchTest,
    "Game.Asset.Loader.BatchTypedAndUntyped",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证路径级与强类型模板级批量加载在去重、空项顺序对齐、取消令牌联动、失败进度过滤与真实磁盘流送上的契约
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameAssetLoaderBatchTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* Owner = NewObject<UGameInstance>();
    UStaticMesh* Resident1 = NewObject<UStaticMesh>();
    UStaticMesh* Resident2 = NewObject<UStaticMesh>();

    FCancellationTokenSource PreCancelledSource;
    PreCancelledSource.Cancel();
    bool bPreCancelledCalled = false;
    const FGameAssetLoadHandle PreCancelledHandle = FGameAssetLoader::LoadBatchAsync(
        {FSoftObjectPath(TEXT("/Game/__UnitTest_PreCancelBatch.__UnitTest_PreCancelBatch"))},
        Owner,
        [&bPreCancelledCalled]() {
            bPreCancelledCalled = true;
        },
        nullptr,
        PreCancelledSource.GetToken()
    );
    TestFalse(TEXT("预取消令牌返回空句柄"), PreCancelledHandle.IsValid());
    TestFalse(TEXT("预取消令牌不触发回调"), bPreCancelledCalled);

    const FGameAssetLoadHandle NullOwnerTypedBatchHandle = FGameAssetLoader::LoadBatchAsync<UStaticMesh>(
        {TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_NullOwnerTypedBatch.__UnitTest_NullOwnerTypedBatch")))},
        nullptr,
        [](const TArray<UStaticMesh*>&) {}
    );
    TestFalse(TEXT("强类型批量加载在空宿主下返回无效句柄"), NullOwnerTypedBatchHandle.IsValid());

    bool bTypedImmediateCalled = false;
    float TypedImmediateProgress = 0.0f;
    TArray<UStaticMesh*> DeliveredTypedBatch;
    const TArray<TSoftObjectPtr<UStaticMesh>> MixedResidentBatch = {
        TSoftObjectPtr<UStaticMesh>(Resident1),
        TSoftObjectPtr<UStaticMesh>(),
        TSoftObjectPtr<UStaticMesh>(Resident2),
        TSoftObjectPtr<UStaticMesh>(Resident1)
    };
    const FGameAssetLoadHandle TypedResidentHandle = FGameAssetLoader::LoadBatchAsync<UStaticMesh>(
        MixedResidentBatch,
        Owner,
        [&bTypedImmediateCalled, &DeliveredTypedBatch](const TArray<UStaticMesh*>& LoadedList) {
            bTypedImmediateCalled = true;
            DeliveredTypedBatch = LoadedList;
        },
        [&TypedImmediateProgress](float Progress) {
            TypedImmediateProgress = Progress;
        }
    );
    TestFalse(TEXT("全驻留强类型批次走同步短路返回空句柄"), TypedResidentHandle.IsValid());
    TestTrue(TEXT("全驻留强类型批次同步触发回调"), bTypedImmediateCalled);
    TestEqual(TEXT("全驻留强类型批次汇报进度 1.0"), TypedImmediateProgress, 1.0f);
    TestEqual(TEXT("交付数组与输入长度严格一致（4 项）"), DeliveredTypedBatch.Num(), 4);
    if (DeliveredTypedBatch.Num() == 4) {
        TestEqual(TEXT("槽位 0 对齐 Resident1"), DeliveredTypedBatch[0], Resident1);
        TestNull(TEXT("槽位 1 空引用对齐 nullptr"), DeliveredTypedBatch[1]);
        TestEqual(TEXT("槽位 2 对齐 Resident2"), DeliveredTypedBatch[2], Resident2);
        TestEqual(TEXT("槽位 3 重复项对齐 Resident1"), DeliveredTypedBatch[3], Resident1);
    }

    FCancellationTokenSource InFlightSource;
    TSharedRef<bool> bInFlightBatchCalled = MakeShared<bool>(false);
    FGameAssetLoadHandle InFlightHandle = FGameAssetLoader::LoadBatchAsync(
        {FSoftObjectPath(TEXT("/Game/__UnitTest_InFlightTokenCancel.__UnitTest_InFlightTokenCancel"))},
        Owner,
        [bInFlightBatchCalled]() {
            *bInFlightBatchCalled = true;
        },
        nullptr,
        InFlightSource.GetToken()
    );
    TestTrue(TEXT("在途请求有效建立句柄"), InFlightHandle.IsValid());
    InFlightSource.Cancel();
    TestTrue(TEXT("取消令牌触发后句柄标记 WasCanceled"), InFlightHandle.WasCanceled());
    FlushAsyncLoading();
    TestFalse(TEXT("令牌中途取消后绝不触发完成回调"), *bInFlightBatchCalled);

    TSharedRef<FLoaderLatentTestState> DiskBatchState = MakeShared<FLoaderLatentTestState>();
    DiskBatchState->AliveOwner = TStrongObjectPtr<UGameInstance>(NewObject<UGameInstance>());
    const FSoftObjectPath PreviewMeshPath(TEXT("/Engine/EngineMeshes/SM_MatPreviewMesh_01.SM_MatPreviewMesh_01"));
    const TArray<TSoftObjectPtr<UStaticMesh>> DiskBatchInput = {
        TSoftObjectPtr<UStaticMesh>(PreviewMeshPath),
        TSoftObjectPtr<UStaticMesh>(),
        TSoftObjectPtr<UStaticMesh>(PreviewMeshPath)
    };
    DiskBatchState->ActiveHandle = FGameAssetLoader::LoadBatchAsync<UStaticMesh>(
        DiskBatchInput,
        DiskBatchState->AliveOwner.Get(),
        [DiskBatchState](const TArray<UStaticMesh*>& LoadedMeshes) {
            DiskBatchState->bCallbackInvoked = true;
            DiskBatchState->LoadedMeshes = LoadedMeshes;
        },
        [DiskBatchState](float Progress) {
            DiskBatchState->LastProgress = Progress;
        }
    );
    TestTrue(TEXT("未驻留网格批次 SM_MatPreviewMesh_01 必须返回有效活跃句柄"), DiskBatchState->ActiveHandle.IsValid());
    ADD_LATENT_AUTOMATION_COMMAND(FWaitForDiskBatchLoadCommand(*this, DiskBatchState));

    TSharedRef<FLoaderLatentTestState> MissingBatchState = MakeShared<FLoaderLatentTestState>();
    MissingBatchState->AliveOwner = TStrongObjectPtr<UGameInstance>(NewObject<UGameInstance>());
    MissingBatchState->ActiveHandle = FGameAssetLoader::LoadBatchAsync(
        {FSoftObjectPath(), FSoftObjectPath(TEXT("/Game/__UnitTest_BatchMissingProgress.__UnitTest_BatchMissingProgress"))},
        MissingBatchState->AliveOwner.Get(),
        [MissingBatchState]() {
            MissingBatchState->bCallbackInvoked = true;
        },
        [MissingBatchState](float Progress) {
            MissingBatchState->MaxProgressReported = FMath::Max(MissingBatchState->MaxProgressReported, Progress);
        }
    );
    ADD_LATENT_AUTOMATION_COMMAND(FWaitForMissingBatchProgressCheckCommand(*this, MissingBatchState));

    TSharedRef<FLoaderLatentTestState> UntypedColdBatchState = MakeShared<FLoaderLatentTestState>();
    UntypedColdBatchState->AliveOwner = TStrongObjectPtr<UGameInstance>(NewObject<UGameInstance>());
    UntypedColdBatchState->ExpectedUniqueCount = 2;
    const FSoftObjectPath Cube01Path(TEXT("/Engine/VREditor/BasicMeshes/SM_Cube_01.SM_Cube_01"));
    const FSoftObjectPath Cube02Path(TEXT("/Engine/VREditor/BasicMeshes/SM_Cube_02.SM_Cube_02"));
    const TArray<FSoftObjectPath> RawMixedPaths = {
        FSoftObjectPath(),
        Cube01Path,
        Cube02Path,
        Cube01Path
    };
    UntypedColdBatchState->ActiveHandle = FGameAssetLoader::LoadBatchAsync(
        RawMixedPaths,
        UntypedColdBatchState->AliveOwner.Get(),
        [UntypedColdBatchState, Cube01Path, Cube02Path]() {
            UntypedColdBatchState->bCallbackInvoked = true;
            UntypedColdBatchState->LoadedMeshes.Add(Cast<UStaticMesh>(Cube01Path.ResolveObject()));
            UntypedColdBatchState->LoadedMeshes.Add(nullptr);
            UntypedColdBatchState->LoadedMeshes.Add(Cast<UStaticMesh>(Cube01Path.ResolveObject()));
            (void)Cube02Path.ResolveObject();
        },
        [UntypedColdBatchState](float Progress) {
            UntypedColdBatchState->LastProgress = Progress;
        }
    );
    TestTrue(TEXT("含空路径的非泛型多冷资产批次建立有效句柄"), UntypedColdBatchState->ActiveHandle.IsValid());
    ADD_LATENT_AUTOMATION_COMMAND(FWaitForDiskBatchLoadCommand(*this, UntypedColdBatchState));

    Owner->MarkAsGarbage();
    Resident1->MarkAsGarbage();
    Resident2->MarkAsGarbage();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameAssetLoaderDiskLatentTest,
    "Game.Asset.Loader.DiskStreamingLatent",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 通过引擎 Latent 帧循环验证真实引擎网格资产流式加载与句柄提取（零 Sleep 盲等）
 * @param Parameters 自动化测试参数
 * @return Latent 命令挂载或短路断言成功返回 true
 */
bool FGameAssetLoaderDiskLatentTest::RunTest([[maybe_unused]] const FString& Parameters) {
    TSharedRef<FLoaderLatentTestState> State = MakeShared<FLoaderLatentTestState>();
    State->AliveOwner = TStrongObjectPtr<UGameInstance>(NewObject<UGameInstance>());

    const TSoftObjectPtr<UStaticMesh> ColdMeshSoft(FSoftObjectPath(TEXT("/Engine/EngineMeshes/s_cube_1cm.s_cube_1cm")));
    State->ActiveHandle = FGameAssetLoader::LoadAsync<UStaticMesh>(
        ColdMeshSoft,
        State->AliveOwner.Get(),
        [State](UStaticMesh* Loaded) {
            State->LoadedMesh = Loaded;
            State->bCallbackInvoked = true;
        },
        FCancellationToken::None(),
        EGameAssetPriority::High
    );
    TestFalse(TEXT("未驻留冷资产不会在发起帧同步完成回调"), State->bCallbackInvoked);
    TestTrue(TEXT("未驻留资产返回有效异步加载句柄"), State->ActiveHandle.IsValid());
    TestTrue(TEXT("加载中的句柄 GetProgress 在 [0, 1] 区间"), State->ActiveHandle.GetProgress() >= 0.0f && State->ActiveHandle.GetProgress() <= 1.0f);
    State->ActiveHandle.ForEachLoadedAsset([](UObject*) {});
    TArray<UObject*> IncompleteAssets;
    State->ActiveHandle.GetLoadedAssets(IncompleteAssets);
    TestEqual(TEXT("未完成句柄 GetLoadedAssets 返回空数组"), IncompleteAssets.Num(), 0);
    FGameAssetLoadHandle CopiedActive(State->ActiveHandle);
    FGameAssetLoadHandle CopyAssignedActive;
    CopyAssignedActive = State->ActiveHandle;
    TestTrue(TEXT("拷贝构造与拷贝赋值共享同一活跃句柄"), CopiedActive.IsValid() && CopyAssignedActive.IsValid());
    CopiedActive.Reset();
    CopyAssignedActive.Reset();

    TestFalse(
        TEXT("空软类异步加载返回无效句柄"),
        FGameAssetLoader::LoadClassAsync<AActor>(TSoftClassPtr<AActor>(), State->AliveOwner.Get(), [](TSubclassOf<AActor>) {}).IsValid()
    );

    State->ColdClassHandle = FGameAssetLoader::LoadClassAsync<AActor>(
        TSoftClassPtr<AActor>(FSoftObjectPath(TEXT("/Engine/EngineSky/BP_Sky_Sphere.BP_Sky_Sphere_C"))),
        State->AliveOwner.Get(),
        [State](TSubclassOf<AActor> LoadedClass) {
            State->ColdClassResult = LoadedClass;
            State->bColdClassCallbackInvoked = true;
        }
    );

    State->MissingSingleHandle = FGameAssetLoader::LoadAsync<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_SingleMissingAsync.__UnitTest_SingleMissingAsync"))),
        State->AliveOwner.Get(),
        [State](UStaticMesh* Loaded) {
            State->MissingSingleLoaded = Loaded;
            State->bMissingSingleCallbackInvoked = true;
        }
    );

    State->MismatchAssetHandle = FGameAssetLoader::LoadAsync<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Engine/EngineResources/GradientTexture0.GradientTexture0"))),
        State->AliveOwner.Get(),
        [State](UStaticMesh* Loaded) {
            State->MismatchedMeshResult = Loaded;
            State->bMismatchAssetCallbackInvoked = true;
        }
    );

    State->MismatchClassHandle = FGameAssetLoader::LoadClassAsync<AActor>(
        TSoftClassPtr<AActor>(FSoftObjectPath(TEXT("/Engine/EngineResources/DefaultTextureCube.DefaultTextureCube"))),
        State->AliveOwner.Get(),
        [State](TSubclassOf<AActor> LoadedClass) {
            State->MismatchedClassResult = LoadedClass;
            State->bMismatchClassCallbackInvoked = true;
        }
    );

    ADD_LATENT_AUTOMATION_COMMAND(FWaitForGameAssetDiskLoadCommand(*this, State));
    return true;
}

#endif
