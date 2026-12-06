/**
 * @file GameAssetCoroTest.cpp
 * @brief FGameAssetLoader 事件驱动 C++20 协程加载原语（无 UWorld 宿主磁盘单/批量流送、值传参防悬垂与跨线程取消）测试
 */

#include "Loader/FGameAssetLoader.h"

#include "Async/Async.h"
#include "Async/FCancellationTokenSource.h"
#include "Async/FGameThreadTaskRunner.h"

#if WITH_AUTOMATION_TESTS

#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"
#include "UObject/StrongObjectPtr.h"

namespace {

struct FCoroLatentTestState {
    TStrongObjectPtr<UGameInstance> AliveOwner;
    TOptional<TGameCoroTask<UStaticMesh*>> SingleTask;
    TOptional<TGameCoroTask<UStaticMesh*>> MissingSingleTask;
    TOptional<TGameCoroTask<TSubclassOf<AActor>>> MissingClassTask;
    TOptional<TGameCoroTask<TGameCoroLoadedAsset<UStaticMesh>>> ColdKeepAliveTask;
    TOptional<TGameCoroTask<TGameCoroLoadedAsset<UStaticMesh>>> MissingKeepAliveTask;
    TOptional<TGameCoroTask<TGameCoroLoadedAsset<UStaticMesh>>> KeepAliveSingleTask;
    TOptional<TGameCoroTask<TGameCoroLoadedBatch<UStaticMesh>>> KeepAliveBatchTask;
    TOptional<TGameCoroTask<TGameCoroLoadedBatch<UStaticMesh>>> EmptyKeepAliveBatchTask;
    TWeakObjectPtr<UStaticMesh> UnrootedSingleWeak;
    TWeakObjectPtr<UStaticMesh> UnrootedBatchWeakA;
    TWeakObjectPtr<UStaticMesh> UnrootedBatchWeakB;
    TOptional<TGameCoroTask<TArray<UStaticMesh*>>> BatchTask;
    int32 FramesWaited = 0;
};

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForCoroDiskSingleCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FCoroLatentTestState>,
    SharedState
);

bool FWaitForCoroDiskSingleCommand::Update() {
    const bool bSingleDone = SharedState->SingleTask.IsSet() && SharedState->SingleTask->IsDone();
    const bool bMissingSingleDone = SharedState->MissingSingleTask.IsSet() && SharedState->MissingSingleTask->IsDone();
    const bool bMissingClassDone = SharedState->MissingClassTask.IsSet() && SharedState->MissingClassTask->IsDone();
    const bool bColdKeepAliveDone = SharedState->ColdKeepAliveTask.IsSet() && SharedState->ColdKeepAliveTask->IsDone();
    const bool bMissingKeepAliveDone = SharedState->MissingKeepAliveTask.IsSet() && SharedState->MissingKeepAliveTask->IsDone();
    if (bSingleDone && bMissingSingleDone && bMissingClassDone && bColdKeepAliveDone && bMissingKeepAliveDone) {
        TestRunner.TestTrue(TEXT("真实磁盘单资产协程进入 Completed 终态"), SharedState->SingleTask->IsCompleted());
        const TGameStatusResult<UStaticMesh*> Result = SharedState->SingleTask->GetResult();
        TestRunner.TestTrue(TEXT("真实磁盘单资产协程结果成功"), Result.IsSuccess());
        if (Result.IsSuccess()) {
            UStaticMesh* LoadedMesh = Result.GetValue();
            TestRunner.TestNotNull(TEXT("真实磁盘单资产协程解析出 MaterialSphere UStaticMesh"), LoadedMesh);
            if (LoadedMesh != nullptr) {
                TestRunner.TestEqual(TEXT("单资产协程结果同帧可安全解引用"), LoadedMesh->GetClass(), UStaticMesh::StaticClass());
            }
        }

        TestRunner.TestTrue(TEXT("缺失单资产协程正常完结不挂死"), SharedState->MissingSingleTask->IsCompleted());
        TestRunner.TestNull(TEXT("缺失单资产协程返回 nullptr"), SharedState->MissingSingleTask->GetResult().GetValue());

        TestRunner.TestTrue(TEXT("缺失软类协程正常完结不挂死"), SharedState->MissingClassTask->IsCompleted());
        TestRunner.TestNull(TEXT("缺失软类协程返回 nullptr"), SharedState->MissingClassTask->GetResult().GetValue().Get());

        TestRunner.TestTrue(TEXT("冷资产保活协程进入 Completed 终态"), SharedState->ColdKeepAliveTask->IsCompleted());
        const TGameStatusResult<TGameCoroLoadedAsset<UStaticMesh>> ColdKeepAliveRes = SharedState->ColdKeepAliveTask->GetResult();
        TestRunner.TestTrue(TEXT("冷资产保活协程结果成功"), ColdKeepAliveRes.IsSuccess());
        if (ColdKeepAliveRes.IsSuccess()) {
            const TGameCoroLoadedAsset<UStaticMesh>& LoadedMesh = ColdKeepAliveRes.GetValue();
            TestRunner.TestNotNull(TEXT("冷资产保活协程加载出 Cone"), LoadedMesh.Asset);
            TestRunner.TestTrue(TEXT("冷资产保活协程持有有效 KeepAliveHandle"), LoadedMesh.KeepAliveHandle.IsValid());
            TestRunner.TestEqual(TEXT("保活协程句柄完成进度为 1.0"), LoadedMesh.KeepAliveHandle.GetProgress(), 1.0f);
            TArray<UObject*> PinnedRawAssets;
            LoadedMesh.KeepAliveHandle.GetLoadedAssets(PinnedRawAssets);
            TestRunner.TestEqual(TEXT("保活协程句柄 GetLoadedAssets 输出 1 项"), PinnedRawAssets.Num(), 1);
        }
        SharedState->ColdKeepAliveTask.Reset();
        TestRunner.TestTrue(TEXT("缺失保活协程完结后自动清空无效句柄"), SharedState->MissingKeepAliveTask->IsCompleted());
        if (SharedState->MissingKeepAliveTask->IsCompleted()) {
            const TGameCoroLoadedAsset<UStaticMesh> MissingKeepRes = SharedState->MissingKeepAliveTask->GetResult().GetValue();
            TestRunner.TestNull(TEXT("缺失保活协程资产指针为空"), MissingKeepRes.Asset);
            TestRunner.TestFalse(TEXT("缺失保活协程自动重置 KeepAliveHandle"), MissingKeepRes.KeepAliveHandle.IsValid());
        }
        SharedState->MissingKeepAliveTask.Reset();
        SharedState->AliveOwner.Reset();
        return true;
    }

    ++SharedState->FramesWaited;
    if (SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待真实磁盘单资产协程完成超时"));
        SharedState->AliveOwner.Reset();
        return true;
    }
    return false;
}

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForCoroKeepAliveGcCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FCoroLatentTestState>,
    SharedState
);

bool FWaitForCoroKeepAliveGcCommand::Update() {
    const bool bSingleDone = SharedState->KeepAliveSingleTask.IsSet() && SharedState->KeepAliveSingleTask->IsDone();
    const bool bBatchDone = SharedState->KeepAliveBatchTask.IsSet() && SharedState->KeepAliveBatchTask->IsDone();
    const bool bEmptyBatchDone = SharedState->EmptyKeepAliveBatchTask.IsSet() && SharedState->EmptyKeepAliveBatchTask->IsDone();
    if (bSingleDone && bBatchDone && bEmptyBatchDone) {
        TestRunner.TestTrue(TEXT("单资产保活协程进入 Completed 终态"), SharedState->KeepAliveSingleTask->IsCompleted());
        {
            TGameCoroLoadedAsset<UStaticMesh> Loaded;
            {
                const TGameStatusResult<TGameCoroLoadedAsset<UStaticMesh>> Result = SharedState->KeepAliveSingleTask->GetResult();
                TestRunner.TestTrue(TEXT("单资产保活协程返回成功"), Result.IsSuccess());
                if (Result.IsSuccess()) {
                    Loaded = Result.GetValue();
                }
            }
            SharedState->KeepAliveSingleTask.Reset();

            TestRunner.TestEqual(TEXT("单资产保活协程解析出无根临时对象"), Loaded.Asset, SharedState->UnrootedSingleWeak.Get());
            TestRunner.TestTrue(TEXT("单资产保活协程结果持有有效 KeepAliveHandle"), Loaded.KeepAliveHandle.IsValid());
            CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
            TestRunner.TestTrue(TEXT("历经完整 CollectGarbage 后受 KeepAliveHandle 保活的无根对象依然存活"), SharedState->UnrootedSingleWeak.IsValid());
            TestRunner.TestTrue(TEXT("GC 后单资产保活对象 IsValid 为真"), IsValid(Loaded.Asset));

            Loaded.KeepAliveHandle.Reset();
            CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
            TestRunner.TestFalse(TEXT("释放 KeepAliveHandle 并再次 GC 后无根对象被正常回收（反空洞证明）"), SharedState->UnrootedSingleWeak.IsValid());
        }

        TestRunner.TestTrue(TEXT("批量保活协程进入 Completed 终态"), SharedState->KeepAliveBatchTask->IsCompleted());
        {
            TGameCoroLoadedBatch<UStaticMesh> LoadedBatch;
            {
                const TGameStatusResult<TGameCoroLoadedBatch<UStaticMesh>> BatchRes = SharedState->KeepAliveBatchTask->GetResult();
                TestRunner.TestTrue(TEXT("批量保活协程返回成功"), BatchRes.IsSuccess());
                if (BatchRes.IsSuccess()) {
                    LoadedBatch = BatchRes.GetValue();
                }
            }
            SharedState->KeepAliveBatchTask.Reset();

            TestRunner.TestEqual(TEXT("批量保活协程返回等长 3 项结果"), LoadedBatch.Assets.Num(), 3);
            if (LoadedBatch.Assets.Num() == 3) {
                TestRunner.TestEqual(TEXT("批量保活槽位 0 对齐对象 A"), LoadedBatch.Assets[0], SharedState->UnrootedBatchWeakA.Get());
                TestRunner.TestNull(TEXT("批量保活槽位 1 空项对齐 nullptr"), LoadedBatch.Assets[1]);
                TestRunner.TestEqual(TEXT("批量保活槽位 2 对齐对象 B"), LoadedBatch.Assets[2], SharedState->UnrootedBatchWeakB.Get());
            }
            TestRunner.TestTrue(TEXT("批量保活协程持有有效 KeepAliveHandle"), LoadedBatch.KeepAliveHandle.IsValid());
            CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
            TestRunner.TestTrue(TEXT("批量保活对象 A 跨 GC 存活"), SharedState->UnrootedBatchWeakA.IsValid());
            TestRunner.TestTrue(TEXT("批量保活对象 B 跨 GC 存活"), SharedState->UnrootedBatchWeakB.IsValid());

            LoadedBatch.KeepAliveHandle.Reset();
            CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
            TestRunner.TestFalse(TEXT("释放批量 KeepAliveHandle 后对象 A 被 GC 回收"), SharedState->UnrootedBatchWeakA.IsValid());
            TestRunner.TestFalse(TEXT("释放批量 KeepAliveHandle 后对象 B 被 GC 回收"), SharedState->UnrootedBatchWeakB.IsValid());
        }

        TestRunner.TestTrue(TEXT("全失败批量保活协程进入 Completed 终态"), SharedState->EmptyKeepAliveBatchTask->IsCompleted());
        {
            const TGameStatusResult<TGameCoroLoadedBatch<UStaticMesh>> EmptyRes = SharedState->EmptyKeepAliveBatchTask->GetResult();
            TestRunner.TestTrue(TEXT("全失败批量保活协程返回成功结构体"), EmptyRes.IsSuccess());
            if (EmptyRes.IsSuccess()) {
                const TGameCoroLoadedBatch<UStaticMesh>& EmptyBatch = EmptyRes.GetValue();
                TestRunner.TestEqual(TEXT("全失败批量保活数组等长为 1"), EmptyBatch.Assets.Num(), 1);
                if (EmptyBatch.Assets.Num() == 1) {
                    TestRunner.TestNull(TEXT("全失败批量保活元素为 nullptr"), EmptyBatch.Assets[0]);
                }
                TestRunner.TestFalse(TEXT("全元素解析为空时自动重置 KeepAliveHandle"), EmptyBatch.KeepAliveHandle.IsValid());
            }
            SharedState->EmptyKeepAliveBatchTask.Reset();
        }

        SharedState->AliveOwner.Reset();
        return true;
    }

    ++SharedState->FramesWaited;
    if (SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待保活协程 GC 存活验证超时"));
        SharedState->AliveOwner.Reset();
        return true;
    }
    return false;
}

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForCoroDiskBatchCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FCoroLatentTestState>,
    SharedState
);

bool FWaitForCoroDiskBatchCommand::Update() {
    if (SharedState->BatchTask.IsSet() && SharedState->BatchTask->IsDone()) {
        TestRunner.TestTrue(TEXT("临时列表入参的真实磁盘批量协程进入 Completed 终态"), SharedState->BatchTask->IsCompleted());
        const TGameStatusResult<TArray<UStaticMesh*>> Result = SharedState->BatchTask->GetResult();
        TestRunner.TestTrue(TEXT("真实磁盘批量协程结果成功"), Result.IsSuccess());
        if (Result.IsSuccess()) {
            const TArray<UStaticMesh*>& LoadedMeshes = Result.GetValue();
            TestRunner.TestEqual(TEXT("批量协程返回与临时输入列表等长的 3 项结果"), LoadedMeshes.Num(), 3);
            if (LoadedMeshes.Num() == 3) {
                TestRunner.TestNotNull(TEXT("槽位 0 成功加载 EngineMeshes/Cylinder UStaticMesh"), LoadedMeshes[0]);
                TestRunner.TestNull(TEXT("槽位 1 空软引用对齐 nullptr"), LoadedMeshes[1]);
                TestRunner.TestEqual(TEXT("槽位 2 重复项与槽位 0 指向同一实例"), LoadedMeshes[2], LoadedMeshes[0]);
            }
        }
        SharedState->AliveOwner.Reset();
        return true;
    }

    ++SharedState->FramesWaited;
    if (SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待真实磁盘批量协程完成超时"));
        SharedState->AliveOwner.Reset();
        return true;
    }
    return false;
}

DEFINE_LATENT_AUTOMATION_COMMAND_TWO_PARAMETER(
    FWaitForCoroDyingOwnerAbortCommand,
    FAutomationTestBase&,
    TestRunner,
    TSharedRef<FCoroLatentTestState>,
    SharedState
);

bool FWaitForCoroDyingOwnerAbortCommand::Update() {
    if (SharedState->SingleTask.IsSet() && SharedState->SingleTask->IsDone()) {
        TestRunner.TestTrue(
            TEXT("挂起期间宿主销毁后流式委托唤醒时协程安全自毁为 Cancelled"),
            SharedState->SingleTask->IsCancelled()
        );
        return true;
    }

    ++SharedState->FramesWaited;
    if (SharedState->FramesWaited > 300) {
        TestRunner.AddError(TEXT("等待宿主销毁后的挂起协程终态通知超时"));
        return true;
    }
    return false;
}

TGameCoroTask<bool> RunNestedChildCancelCoro(
    UObject* InOwner,
    FCancellationToken InChildToken,
    TSharedRef<bool> OutResumedOnGameThread
) {
    co_await Game::Coro::BindContext(InOwner);
    const TGameStatusResult<UStaticMesh*> ChildResult = co_await FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_CoroNestedWorkerCancel.__UnitTest_CoroNestedWorkerCancel"))),
        InOwner,
        InChildToken
    );
    *OutResumedOnGameThread = IsInGameThread();
    co_return ChildResult.IsFailure() && ChildResult.GetError().ErrorCode == Game::CommonErrorCodes::Cancelled;
}

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameAssetCoroSingleAndClassTest,
    "Game.Asset.Coro.SingleAndClassLoad",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证事件驱动单资产与单类协程在无 UWorld 宿主下的真实磁盘流送、驻留直返、空宿主自毁与跨继承树类型拦截
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameAssetCoroSingleAndClassTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* OwnerWithoutWorld = NewObject<UGameInstance>();
    UStaticMesh* ResidentMesh = NewObject<UStaticMesh>();
    UGameInstance* MismatchTarget = NewObject<UGameInstance>();

    TGameCoroTask<UStaticMesh*> NullOwnerTask = FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(ResidentMesh),
        nullptr
    );
    TestTrue(TEXT("空宿主协程立即中止进入终态"), NullOwnerTask.IsDone());
    TestTrue(TEXT("空宿主协程状态为 Cancelled"), NullOwnerTask.IsCancelled());

    TGameCoroTask<UStaticMesh*> NullAssetTask = FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(),
        OwnerWithoutWorld
    );
    TestTrue(TEXT("空软引用协程立即完成"), NullAssetTask.IsCompleted());
    TestNull(TEXT("空软引用协程返回 nullptr"), NullAssetTask.GetResult().GetValue());

    TGameCoroTask<UStaticMesh*> ResidentTask = FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(ResidentMesh),
        OwnerWithoutWorld
    );
    TestTrue(TEXT("驻留资产协程零挂起立即完成"), ResidentTask.IsCompleted());
    TestEqual(TEXT("驻留资产协程返回正确实例"), ResidentTask.GetResult().GetValue(), ResidentMesh);

    TGameCoroTask<UStaticMesh*> MismatchAssetTask = FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>{FSoftObjectPath(MismatchTarget)},
        OwnerWithoutWorld
    );
    TestTrue(TEXT("类型不匹配资产协程立即完成"), MismatchAssetTask.IsCompleted());
    TestNull(TEXT("类型不匹配资产协程返回 nullptr"), MismatchAssetTask.GetResult().GetValue());

    TGameCoroTask<TSubclassOf<AActor>> ValidClassTask = FGameAssetLoader::LoadClassAsyncCoro<AActor>(
        TSoftClassPtr<AActor>(AActor::StaticClass()),
        OwnerWithoutWorld
    );
    TestTrue(TEXT("有效软类协程立即完成"), ValidClassTask.IsCompleted());
    TestEqual(TEXT("有效软类协程返回 AActor::StaticClass()"), ValidClassTask.GetResult().GetValue().Get(), AActor::StaticClass());

    TGameCoroTask<TSubclassOf<AActor>> WrongHierarchyClassTask = FGameAssetLoader::LoadClassAsyncCoro<AActor>(
        TSoftClassPtr<AActor>{FSoftObjectPath(UGameInstance::StaticClass())},
        OwnerWithoutWorld
    );
    TestTrue(TEXT("不兼容基类的软类协程完成"), WrongHierarchyClassTask.IsCompleted());
    TestNull(TEXT("非 AActor 子类的软类协程必须返回 nullptr"), WrongHierarchyClassTask.GetResult().GetValue().Get());

    TSharedRef<FCoroLatentTestState> DiskSingleState = MakeShared<FCoroLatentTestState>();
    DiskSingleState->AliveOwner = TStrongObjectPtr<UGameInstance>(NewObject<UGameInstance>());
    DiskSingleState->SingleTask.Emplace(FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Engine/EngineMeshes/MaterialSphere.MaterialSphere"))),
        DiskSingleState->AliveOwner.Get(),
        FCancellationToken::None(),
        EGameAssetPriority::High
    ));
    TestFalse(TEXT("未驻留网格 MaterialSphere 发起单资产协程必须进入挂起流送态"), DiskSingleState->SingleTask->IsDone());

    DiskSingleState->MissingSingleTask.Emplace(FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_CoroSingleMissing.__UnitTest_CoroSingleMissing"))),
        DiskSingleState->AliveOwner.Get()
    ));
    DiskSingleState->MissingClassTask.Emplace(FGameAssetLoader::LoadClassAsyncCoro<AActor>(
        TSoftClassPtr<AActor>(FSoftObjectPath(TEXT("/Game/__UnitTest_CoroClassMissing.__UnitTest_CoroClassMissing"))),
        DiskSingleState->AliveOwner.Get()
    ));
    DiskSingleState->ColdKeepAliveTask.Emplace(FGameAssetLoader::LoadAsyncWithHandleCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Engine/BasicShapes/Cone.Cone"))),
        DiskSingleState->AliveOwner.Get()
    ));
    DiskSingleState->MissingKeepAliveTask.Emplace(FGameAssetLoader::LoadAsyncWithHandleCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_HandleCoroMissing.__UnitTest_HandleCoroMissing"))),
        DiskSingleState->AliveOwner.Get()
    ));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitForCoroDiskSingleCommand(*this, DiskSingleState));

    TGameCoroTask<TSubclassOf<AActor>> NullSoftClassCoro = FGameAssetLoader::LoadClassAsyncCoro<AActor>(
        TSoftClassPtr<AActor>(),
        OwnerWithoutWorld
    );
    TestTrue(TEXT("空软类协程立即完成并返回空"), NullSoftClassCoro.IsCompleted() && NullSoftClassCoro.GetResult().GetValue().Get() == nullptr);

    TGameCoroTask<TGameCoroLoadedAsset<UStaticMesh>> NullHandleCoro = FGameAssetLoader::LoadAsyncWithHandleCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(),
        OwnerWithoutWorld
    );
    TestTrue(TEXT("空软引用保活协程立即完成"), NullHandleCoro.IsCompleted());
    if (NullHandleCoro.IsCompleted()) {
        const TGameCoroLoadedAsset<UStaticMesh> NullLoaded = NullHandleCoro.GetResult().GetValue();
        TestNull(TEXT("空软引用保活协程资产指针为空"), NullLoaded.Asset);
        TestFalse(TEXT("空软引用保活协程句柄无效"), NullLoaded.KeepAliveHandle.IsValid());
    }

    TGameCoroTask<TGameCoroLoadedBatch<UStaticMesh>> EmptyHandleBatchCoro = FGameAssetLoader::LoadBatchAsyncWithHandleCoro<UStaticMesh>(
        {},
        OwnerWithoutWorld
    );
    TestTrue(TEXT("空数组批量保活协程立即完成"), EmptyHandleBatchCoro.IsCompleted());
    if (EmptyHandleBatchCoro.IsCompleted()) {
        const TGameCoroLoadedBatch<UStaticMesh> EmptyLoaded = EmptyHandleBatchCoro.GetResult().GetValue();
        TestEqual(TEXT("空数组批量保活协程返回 0 项"), EmptyLoaded.Assets.Num(), 0);
        TestFalse(TEXT("空数组批量保活协程句柄无效"), EmptyLoaded.KeepAliveHandle.IsValid());
    }

    OwnerWithoutWorld->MarkAsGarbage();
    ResidentMesh->MarkAsGarbage();
    MismatchTarget->MarkAsGarbage();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameAssetCoroBatchAndCancellationTest,
    "Game.Asset.Coro.BatchAndCancellation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证批量协程临时列表按值传参的真实磁盘流送、去重顺序对齐，以及主线程与后台工作线程的中途取消与宿主销毁自毁
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameAssetCoroBatchAndCancellationTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UGameInstance* Owner = NewObject<UGameInstance>();
    UStaticMesh* Resident1 = NewObject<UStaticMesh>();

    TGameCoroTask<TArray<UStaticMesh*>> EmptyTask = FGameAssetLoader::LoadBatchAsyncCoro<UStaticMesh>(
        {},
        Owner
    );
    TestTrue(TEXT("空数组批量协程立即完成"), EmptyTask.IsCompleted());
    TestEqual(TEXT("空数组批量协程返回 0 项"), EmptyTask.GetResult().GetValue().Num(), 0);

    const TArray<TSoftObjectPtr<UStaticMesh>> ResidentAndNullList = {
        TSoftObjectPtr<UStaticMesh>(Resident1),
        TSoftObjectPtr<UStaticMesh>()
    };
    TGameCoroTask<TArray<UStaticMesh*>> FastBatchTask = FGameAssetLoader::LoadBatchAsyncCoro<UStaticMesh>(
        ResidentAndNullList,
        Owner
    );
    TestTrue(TEXT("全驻留含空槽位的批量协程零挂起立即完成"), FastBatchTask.IsCompleted());
    const TArray<UStaticMesh*> FastResults = FastBatchTask.GetResult().GetValue();
    TestEqual(TEXT("全驻留批量协程返回 2 项"), FastResults.Num(), 2);
    if (FastResults.Num() == 2) {
        TestEqual(TEXT("第 0 项匹配 Resident1"), FastResults[0], Resident1);
        TestNull(TEXT("第 1 项空槽位对齐 nullptr"), FastResults[1]);
    }

    FCancellationTokenSource MidFlightTokenSource;
    TGameCoroTask<UStaticMesh*> TokenCancelTask = FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_CoroTokenCancel.__UnitTest_CoroTokenCancel"))),
        Owner,
        MidFlightTokenSource.GetToken()
    );
    TestFalse(TEXT("未驻留路径协程进入挂起等待态"), TokenCancelTask.IsDone());
    MidFlightTokenSource.Cancel();
    TestTrue(TEXT("触发 CancellationToken 后挂起协程立即转为已结束"), TokenCancelTask.IsDone());
    TestTrue(TEXT("触发 CancellationToken 后协程状态为 Cancelled"), TokenCancelTask.IsCancelled());

    TGameCoroTask<TArray<UStaticMesh*>> DirectCancelBatchTask = FGameAssetLoader::LoadBatchAsyncCoro<UStaticMesh>(
        {TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_CoroDirectCancel.__UnitTest_CoroDirectCancel")))},
        Owner
    );
    TestFalse(TEXT("批量未驻留路径协程进入挂起态"), DirectCancelBatchTask.IsDone());
    TestTrue(TEXT("主动调用 Task.Cancel() 首次成功"), DirectCancelBatchTask.Cancel());
    TestTrue(TEXT("Task.Cancel() 后协程立即处于 Cancelled 终态"), DirectCancelBatchTask.IsCancelled());

    FCancellationTokenSource WorkerTokenSource;
    TGameCoroTask<UStaticMesh*> WorkerTokenCancelTask = FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_CoroWorkerToken.__UnitTest_CoroWorkerToken"))),
        Owner,
        WorkerTokenSource.GetToken()
    );
    TestFalse(TEXT("工作线程令牌取消前协程处于挂起态"), WorkerTokenCancelTask.IsDone());
    TFuture<void> WorkerTokenFuture = Async(EAsyncExecution::ThreadPool, [&WorkerTokenSource]() {
        WorkerTokenSource.Cancel();
    });
    WorkerTokenFuture.Wait();
    FGameThreadTaskRunner::FlushInFlightTasks();
    TestTrue(TEXT("工作线程触发 Token.Cancel() 后在主线程安全完成 Cancelled 终态"), WorkerTokenCancelTask.IsCancelled());

    FCancellationTokenSource NestedChildTokenSource;
    TSharedRef<bool> bParentResumedOnGameThread = MakeShared<bool>(false);
    TGameCoroTask<bool> NestedParentTask = RunNestedChildCancelCoro(
        Owner,
        NestedChildTokenSource.GetToken(),
        bParentResumedOnGameThread
    );
    TestFalse(TEXT("嵌套父协程等待子资产协程挂起中"), NestedParentTask.IsDone());
    TFuture<void> NestedWorkerCancelFuture = Async(EAsyncExecution::ThreadPool, [&NestedChildTokenSource]() {
        NestedChildTokenSource.Cancel();
    });
    NestedWorkerCancelFuture.Wait();
    FGameThreadTaskRunner::FlushInFlightTasks();
    TestTrue(TEXT("工作线程取消子令牌后嵌套父协程正常恢复完成"), NestedParentTask.IsCompleted());
    TestTrue(TEXT("嵌套父协程绝不被劫持到工作线程，严格在 GameThread 恢复"), *bParentResumedOnGameThread);
    if (NestedParentTask.IsCompleted()) {
        TestTrue(TEXT("嵌套父协程正确收到子协程 Cancelled 错误码"), NestedParentTask.GetResult().GetValue());
    }

    TGameCoroTask<UStaticMesh*> WorkerDirectCancelTask = FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_CoroWorkerDirect.__UnitTest_CoroWorkerDirect"))),
        Owner
    );
    TestFalse(TEXT("工作线程直接取消前协程处于挂起态"), WorkerDirectCancelTask.IsDone());
    TFuture<bool> WorkerDirectFuture = Async(EAsyncExecution::ThreadPool, [&WorkerDirectCancelTask]() {
        return WorkerDirectCancelTask.Cancel();
    });
    TestTrue(TEXT("工作线程调用 Task.Cancel() 返回成功"), WorkerDirectFuture.Get());
    TestTrue(TEXT("工作线程调用 Task.Cancel() 后协程状态为 Cancelled"), WorkerDirectCancelTask.IsCancelled());
    FGameThreadTaskRunner::FlushInFlightTasks();

    TSharedRef<FCoroLatentTestState> DiskBatchState = MakeShared<FCoroLatentTestState>();
    DiskBatchState->AliveOwner = TStrongObjectPtr<UGameInstance>(NewObject<UGameInstance>());
    const FSoftObjectPath CylinderPath(TEXT("/Engine/EngineMeshes/Cylinder.Cylinder"));
    DiskBatchState->BatchTask.Emplace(FGameAssetLoader::LoadBatchAsyncCoro<UStaticMesh>(
        {
            TSoftObjectPtr<UStaticMesh>(CylinderPath),
            TSoftObjectPtr<UStaticMesh>(),
            TSoftObjectPtr<UStaticMesh>(CylinderPath)
        },
        DiskBatchState->AliveOwner.Get(),
        FCancellationToken::None(),
        EGameAssetPriority::High
    ));
    TestFalse(TEXT("未驻留网格 EngineMeshes/Cylinder 发起批量协程必须进入挂起流送态"), DiskBatchState->BatchTask->IsDone());
    ADD_LATENT_AUTOMATION_COMMAND(FWaitForCoroDiskBatchCommand(*this, DiskBatchState));

    TSharedRef<FCoroLatentTestState> DyingState = MakeShared<FCoroLatentTestState>();
    UGameInstance* DyingCoroOwner = NewObject<UGameInstance>();
    DyingState->SingleTask.Emplace(FGameAssetLoader::LoadAsyncCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/__UnitTest_CoroOwnerDie.__UnitTest_CoroOwnerDie"))),
        DyingCoroOwner
    ));
    DyingCoroOwner->MarkAsGarbage();
    ADD_LATENT_AUTOMATION_COMMAND(FWaitForCoroDyingOwnerAbortCommand(*this, DyingState));

    TSharedRef<FCoroLatentTestState> KeepAliveState = MakeShared<FCoroLatentTestState>();
    KeepAliveState->AliveOwner = TStrongObjectPtr<UGameInstance>(NewObject<UGameInstance>());
    UStaticMesh* UnrootedSingle = NewObject<UStaticMesh>();
    KeepAliveState->UnrootedSingleWeak = UnrootedSingle;
    KeepAliveState->KeepAliveSingleTask.Emplace(FGameAssetLoader::LoadAsyncWithHandleCoro<UStaticMesh>(
        TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(UnrootedSingle)),
        KeepAliveState->AliveOwner.Get()
    ));

    UStaticMesh* UnrootedBatchA = NewObject<UStaticMesh>();
    UStaticMesh* UnrootedBatchB = NewObject<UStaticMesh>();
    KeepAliveState->UnrootedBatchWeakA = UnrootedBatchA;
    KeepAliveState->UnrootedBatchWeakB = UnrootedBatchB;
    KeepAliveState->KeepAliveBatchTask.Emplace(FGameAssetLoader::LoadBatchAsyncWithHandleCoro<UStaticMesh>(
        TArray<TSoftObjectPtr<UStaticMesh>>{
            TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(UnrootedBatchA)),
            TSoftObjectPtr<UStaticMesh>(),
            TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(UnrootedBatchB))
        },
        KeepAliveState->AliveOwner.Get()
    ));

    UGameInstance* UnrootedWrongType = NewObject<UGameInstance>();
    KeepAliveState->EmptyKeepAliveBatchTask.Emplace(FGameAssetLoader::LoadBatchAsyncWithHandleCoro<UStaticMesh>(
        TArray<TSoftObjectPtr<UStaticMesh>>{
            TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(UnrootedWrongType))
        },
        KeepAliveState->AliveOwner.Get()
    ));
    ADD_LATENT_AUTOMATION_COMMAND(FWaitForCoroKeepAliveGcCommand(*this, KeepAliveState));

    {
        FGameAssetLoadHandle OffThreadCancelHandle = FGameAssetLoader::LoadBatchAsync(
            TArray<FSoftObjectPath>{FSoftObjectPath(TEXT("/Game/__UnitTest_OffThreadHandle.__UnitTest_OffThreadHandle"))},
            Owner,
            []() {}
        );
        TestTrue(TEXT("非主线程取消测试前置：句柄初始有效"), OffThreadCancelHandle.IsValid());
        FGameAssetLoadHandle GtObserver = OffThreadCancelHandle;

        FGameAssetLoadHandle OffThreadDestructHandle = FGameAssetLoader::LoadBatchAsync(
            TArray<FSoftObjectPath>{FSoftObjectPath(TEXT("/Game/__UnitTest_OffThreadDestruct.__UnitTest_OffThreadDestruct"))},
            Owner,
            []() {}
        );
        TestTrue(TEXT("非主线程析构测试前置：句柄初始有效"), OffThreadDestructHandle.IsValid());

        FGameAssetLoadHandle OffThreadAssignHandle = FGameAssetLoader::LoadBatchAsync(
            TArray<FSoftObjectPath>{FSoftObjectPath(TEXT("/Game/__UnitTest_OffThreadAssign.__UnitTest_OffThreadAssign"))},
            Owner,
            []() {}
        );
        TestTrue(TEXT("非主线程赋值测试前置：句柄初始有效"), OffThreadAssignHandle.IsValid());

        FGameAssetLoadHandle OffThreadResetHandle = FGameAssetLoader::LoadBatchAsync(
            TArray<FSoftObjectPath>{FSoftObjectPath(TEXT("/Game/__UnitTest_OffThreadReset.__UnitTest_OffThreadReset"))},
            Owner,
            []() {}
        );
        TestTrue(TEXT("非主线程独立 Reset 测试前置：句柄初始有效"), OffThreadResetHandle.IsValid());

        TFuture<void> OffThreadFuture = Async(
            EAsyncExecution::ThreadPool,
            [CancelHandle = MoveTemp(OffThreadCancelHandle),
             ResetHandle = MoveTemp(OffThreadResetHandle),
             DestructHandle = MoveTemp(OffThreadDestructHandle),
             AssignHandle = MoveTemp(OffThreadAssignHandle)]() mutable {
                CancelHandle.Cancel();
                ResetHandle.Reset();

                FGameAssetLoadHandle CopyTarget = AssignHandle;
                CopyTarget = FGameAssetLoadHandle();
                AssignHandle = MoveTemp(CopyTarget);
                (void)DestructHandle;
            }
        );
        OffThreadFuture.Wait();
        FGameThreadTaskRunner::CancelAllPendingTasks();
        FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);

        TestTrue(TEXT("非主线程 Cancel 经 AsyncTask 回投且不受全局取消纪元跳过，句柄已置取消态"), GtObserver.WasCanceled());
        TestFalse(TEXT("非主线程 Cancel 生效后主线程观测句柄失效"), GtObserver.IsValid());
    }

    Owner->MarkAsGarbage();
    Resident1->MarkAsGarbage();
    return true;
}

#endif
