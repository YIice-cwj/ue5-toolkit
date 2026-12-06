/**
 * @file UObjectPoolTest.cpp
 * @brief 非 Actor 纯 UObject 对象池生命周期、容量约束、载荷指纹、回调重入与 GC 保护自动化测试
 */

#include "Subsystem/UObjectPoolSubsystem.h"

#include "Tests/AGamePoolableTestActor.h"
#include "Tests/UGamePoolableTestObject.h"

#if WITH_AUTOMATION_TESTS

#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/Texture.h"
#include "Misc/AutomationTest.h"
#include "Tests/GamePoolTestUtils.h"
#include "UObject/UObjectGlobals.h"

using Game::Pool::TestUtils::GetTestWorld;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameNonActorUObjectPoolTest,
    "Game.Pool.UObjectPoolLifecycle",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证非 Actor 纯 UObject 对象池预热、借出、复用、容量上限裁剪、回调重入防护、载荷与 GC 强引用保护
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameNonActorUObjectPoolTest::RunTest([[maybe_unused]] const FString& Parameters) {
    UWorld* World = GetTestWorld();
    TestNotNull(TEXT("测试世界有效"), World);
    if (!World) {
        return false;
    }

    UObjectPoolSubsystem* Pool = World->GetSubsystem<UObjectPoolSubsystem>();
    TestNotNull(TEXT("对象池子系统有效"), Pool);
    if (!Pool) {
        return false;
    }

    const TSubclassOf<UObject> ObjClass = UGamePoolableTestObject::StaticClass();
    Pool->ClearObjectPool(ObjClass);
    Pool->SetMaxObjectPoolCapacity(ObjClass, 100);

    const TGameStatusResult<UObject*> RejectActorRes = Pool->AcquireObject(AGamePoolableTestActor::StaticClass());
    TestTrue(TEXT("拒绝使用 AcquireObject 借出 AActor 派生类"), RejectActorRes.IsFailure());
    TestEqual(TEXT("错误归属 ModuleId::Pool"), RejectActorRes.GetError().ModuleId, Game::ModuleId::Pool);
    TestEqual(TEXT("错误码为 InvalidClass"), RejectActorRes.GetError().ErrorCode, Game::PoolErrorCodes::InvalidClass);

    TestTrue(TEXT("空类型借出返回失败"), Pool->AcquireObject(nullptr).IsFailure());

    Pool->PrewarmObjectPool(ObjClass, 3);
    FPoolStats Stats = Pool->GetObjectPoolStats(ObjClass);
    TestEqual(TEXT("UObject 预热后空闲数为 3"), Stats.IdleCount, 3);
    TestEqual(TEXT("UObject 预热后活跃数为 0"), Stats.ActiveCount, 0);
    TestEqual(TEXT("UObject 预热后总数为 3"), Stats.TotalCount, 3);

    Pool->SetMaxObjectPoolCapacity(ObjClass, 1);
    Stats = Pool->GetObjectPoolStats(ObjClass);
    TestEqual(TEXT("收缩 UObject 池容量上限立即裁剪空闲实例至 1"), Stats.IdleCount, 1);

    const TGameStatusResult<UGamePoolableTestObject*> ObjARes = Pool->AcquireObject<UGamePoolableTestObject>();
    TestTrue(TEXT("首次借出纯 UObject 成功"), ObjARes.IsSuccess());
    UGamePoolableTestObject* ObjA = ObjARes.GetValue();
    TestNotNull(TEXT("首次借出纯 UObject 实例有效"), ObjA);
    if (!ObjA) {
        return false;
    }
    TestEqual(TEXT("借出触发纯 UObject 的 OnAcquireFromPool 回调"), ObjA->AcquireCount, 1);
    ObjA->PayloadValue = 42;

    const TGameStatusResult<UGamePoolableTestObject*> ObjBRes = Pool->AcquireObject<UGamePoolableTestObject>();
    TestTrue(TEXT("借出第二个实例成功"), ObjBRes.IsSuccess());
    UGamePoolableTestObject* ObjB = ObjBRes.GetValue();
    TestNotNull(TEXT("空闲耗尽时自动 NewObject 扩容借出第二个实例"), ObjB);
    Stats = Pool->GetObjectPoolStats(ObjClass);
    TestEqual(TEXT("两个活跃实例计数为 2"), Stats.ActiveCount, 2);
    TestEqual(TEXT("空闲数为 0"), Stats.IdleCount, 0);

    TestTrue(TEXT("归还 ObjA 成功"), Pool->ReleaseObject(ObjA).IsSuccess());
    TestEqual(TEXT("归还触发纯 UObject 的 OnReleaseToPool 回调"), ObjA->ReleaseCount, 1);
    TestTrue(TEXT("归还 ObjB 成功"), Pool->ReleaseObject(ObjB).IsSuccess());

    Stats = Pool->GetObjectPoolStats(ObjClass);
    TestEqual(TEXT("受容量上限 1 约束仅保留 1 个空闲实例"), Stats.IdleCount, 1);
    TestEqual(TEXT("全部归还后活跃数为 0"), Stats.ActiveCount, 0);

    CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
    TestTrue(TEXT("触发全量 GC 后池内空闲 UObject 仍受 AddReferencedObjects 保护存活且不被常规 GC Trim 误清"), IsValid(ObjA));
    TestEqual(TEXT("常规全量 GC 后池内空闲数维持 1"), Pool->GetObjectPoolStats(ObjClass).IdleCount, 1);

    const TGameStatusResult<UGamePoolableTestObject*> ReusedObjRes = Pool->AcquireObject<UGamePoolableTestObject>();
    TestTrue(TEXT("复用借出成功"), ReusedObjRes.IsSuccess());
    UGamePoolableTestObject* ReusedObj = ReusedObjRes.GetValue();
    TestEqual(TEXT("再次借出精确复用池内缓存的同一 UObject 指针"), ReusedObj, ObjA);
    TestEqual(TEXT("复用实例累计借出计数为 2"), ReusedObj->AcquireCount, 2);

    CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
    TestTrue(TEXT("触发全量 GC 后活跃借出态 UObject 同样受 AddReferencedObjects 保护存活"), IsValid(ReusedObj));
    TestTrue(TEXT("归还复用对象成功"), Pool->ReleaseObject(ReusedObj).IsSuccess());

    UGamePoolableTestObject* ExternalObj = NewObject<UGamePoolableTestObject>(World);
    TestTrue(TEXT("非池属外部 UObject 归还返回失败"), Pool->ReleaseObject(ExternalObj).IsFailure());
    TestEqual(TEXT("非池属外部 UObject 归还不触发回调"), ExternalObj->ReleaseCount, 0);

    Pool->SetMaxObjectPoolCapacity(ObjClass, 10);
    ReusedObj->AcquireCallback = [Pool](UGamePoolableTestObject* Self) {
        (void)Pool->ReleaseObject(Self);
    };
    const TGameStatusResult<UGamePoolableTestObject*> SelfReleasedRes = Pool->AcquireObject<UGamePoolableTestObject>();
    TestTrue(TEXT("OnAcquire 内自归还的 UObject 返回失败"), SelfReleasedRes.IsFailure());
    Stats = Pool->GetObjectPoolStats(ObjClass);
    TestEqual(TEXT("自归还后活跃数为 0"), Stats.ActiveCount, 0);
    TestEqual(TEXT("自归还后空闲数为 1"), Stats.IdleCount, 1);

    ReusedObj->AcquireCallback = nullptr;
    ReusedObj->PayloadAcquireCallback = [Pool](UGamePoolableTestObject* Self) {
        (void)Pool->ReleaseObject(Self);
    };
    const TGameStatusResult<UGamePoolableTestObject*> PayloadSelfReleaseRes =
        Pool->AcquireObjectWithPayload<UGamePoolableTestObject>(ObjClass, 555);
    TestTrue(TEXT("OnAcquireFromPoolWithPayload 内自归还被拦截为失败"), PayloadSelfReleaseRes.IsFailure());
    TestEqual(TEXT("载荷回调自归还后活跃数为 0"), Pool->GetObjectPoolStats(ObjClass).ActiveCount, 0);

    ReusedObj->PayloadAcquireCallback = nullptr;
    ReusedObj->AcquireCallback = [](UGamePoolableTestObject* Self) {
        Self->MarkAsGarbage();
    };
    const TGameStatusResult<UGamePoolableTestObject*> SelfDestroyedRes = Pool->AcquireObject<UGamePoolableTestObject>();
    TestTrue(TEXT("OnAcquire 内被标记回收的 UObject 返回失败"), SelfDestroyedRes.IsFailure());
    Stats = Pool->GetObjectPoolStats(ObjClass);
    TestEqual(TEXT("自回收后活跃数归零"), Stats.ActiveCount, 0);
    TestEqual(TEXT("自回收后空闲数归零"), Stats.IdleCount, 0);

    Pool->PrewarmObjectPool(ObjClass, 2);
    Pool->ClearAllPools();
    Stats = Pool->GetObjectPoolStats(ObjClass);
    TestEqual(TEXT("ClearAllPools 同步清空所有 UObject 空闲池"), Stats.IdleCount, 0);

    const int32 CustomPayload = 777;
    const TGameStatusResult<UGamePoolableTestObject*> PayloadObjRes =
        Pool->AcquireObjectWithPayload<UGamePoolableTestObject>(ObjClass, CustomPayload);
    TestTrue(TEXT("带载荷借出纯 UObject 成功"), PayloadObjRes.IsSuccess());
    UGamePoolableTestObject* PayloadObj = PayloadObjRes.GetValue();
    TestNotNull(TEXT("带载荷借出实例有效"), PayloadObj);
    TestEqual(TEXT("载荷值正确分发至纯 UObject"), PayloadObj->PayloadValue, 777);

    const TGameStatusResult<TPooledObjectHandle<UGamePoolableTestObject>> PayloadHandleRes =
        Pool->AcquireObjectHandleWithPayload<UGamePoolableTestObject>(ObjClass, 888);
    TestTrue(TEXT("带载荷借出安全句柄成功"), PayloadHandleRes.IsSuccess());
    TPooledObjectHandle<UGamePoolableTestObject> PayloadHandle = PayloadHandleRes.GetValue();
    TestTrue(TEXT("安全句柄有效"), PayloadHandle.IsValid());
    TestEqual(TEXT("句柄对象载荷分发正确"), PayloadHandle.Get()->PayloadValue, 888);

    {
        TGameStatusResult<TScopedPoolRental<UGamePoolableTestObject>> ScopedPayloadRes =
            Pool->AcquireScopedObjectWithPayload<UGamePoolableTestObject>(ObjClass, 999);
        TestTrue(TEXT("带载荷借出 RAII UObject 租约成功"), ScopedPayloadRes.IsSuccess());
        TScopedPoolRental<UGamePoolableTestObject> ScopedPayload = ScopedPayloadRes.ExtractValue();
        TestEqual(TEXT("RAII 租约载荷分发正确"), (*ScopedPayload).PayloadValue, 999);
    }

    TestTrue(TEXT("延迟归还句柄对象成功"), Pool->ReleaseObjectDeferred(PayloadHandle.Get()).IsSuccess());
    TestTrue(TEXT("延迟归还普通对象成功"), Pool->ReleaseObjectDeferred(PayloadObj).IsSuccess());
    const int32 HarvestedCount = Pool->ProcessDeferredReleases(64);
    TestEqual(TEXT("批量处理延迟归还收割2个UObject实例"), HarvestedCount, 2);

    UGamePoolableTestObject* ReenterObj = Pool->AcquireObject<UGamePoolableTestObject>(ObjClass).GetValue();
    TestNotNull(TEXT("UObject 跨类重入测试对象有效"), ReenterObj);
    if (ReenterObj != nullptr) {
        UObject* NestedAcquiredDuringRelease = nullptr;
        UObject* NestedAcquiredDuringAcquire = nullptr;
        ReenterObj->ReleaseCallback = [Pool, &NestedAcquiredDuringRelease](UGamePoolableTestObject*) {
            TGameStatusResult<USceneComponent*> Nested = Pool->AcquireObject<USceneComponent>(USceneComponent::StaticClass());
            if (Nested.IsSuccess()) {
                NestedAcquiredDuringRelease = Nested.GetValue();
            }
        };
        ReenterObj->AcquireCallback = [Pool, &NestedAcquiredDuringAcquire](UGamePoolableTestObject*) {
            TGameStatusResult<USceneComponent*> Nested = Pool->AcquireObject<USceneComponent>(USceneComponent::StaticClass());
            if (Nested.IsSuccess()) {
                NestedAcquiredDuringAcquire = Nested.GetValue();
            }
        };
        TestTrue(TEXT("UObject 归还回调内重入新类别成功且不悬空"), Pool->ReleaseObject(ReenterObj).IsSuccess());
        TestNotNull(TEXT("OnReleaseToPool 内重入借出纯 UObject 成功"), NestedAcquiredDuringRelease);

        TGameStatusResult<UGamePoolableTestObject*> ReacquiredObj = Pool->AcquireObject<UGamePoolableTestObject>(ObjClass);
        TestTrue(TEXT("UObject 借出回调内重入新类别成功且不悬空"), ReacquiredObj.IsSuccess());
        TestNotNull(TEXT("OnAcquireFromPool 内重入借出纯 UObject 成功"), NestedAcquiredDuringAcquire);

        ReenterObj->ReleaseCallback = nullptr;
        ReenterObj->AcquireCallback = nullptr;
        (void)Pool->ReleaseObject(ReenterObj);
        if (NestedAcquiredDuringRelease != nullptr) {
            (void)Pool->ReleaseObject(NestedAcquiredDuringRelease);
        }
        if (NestedAcquiredDuringAcquire != nullptr) {
            (void)Pool->ReleaseObject(NestedAcquiredDuringAcquire);
        }
    }

    Pool->ClearAllPools();

    TestTrue(TEXT("空 UObject 归还返回 InvalidInstance"), Pool->ReleaseObject(static_cast<UObject*>(nullptr)).IsFailure());
    TestTrue(
        TEXT("非池属孤立 UObject 归还返回 NotOwnedActiveInstance"),
        Pool->ReleaseObject(NewObject<UGamePoolableTestObject>(GetTransientPackage())).IsFailure()
    );
    Pool->PrewarmObjectPool(nullptr, 1);
    Pool->PrewarmObjectPool(ObjClass, 0);
    Pool->SetMaxObjectPoolCapacity(nullptr, 1);
    Pool->SetMaxObjectPoolCapacity(ObjClass, 0);
    Pool->SetObjectPoolEvictionSettings(nullptr, FPoolEvictionSettings{});
    TestFalse(TEXT("nullptr 类查询 UObject EvictionSettings 默认未启用"), Pool->GetObjectPoolEvictionSettings(nullptr).bEnableEviction);
    TestFalse(TEXT("未设置类的 UObject EvictionSettings 默认未启用"), Pool->GetObjectPoolEvictionSettings(ObjClass).bEnableEviction);
    TestEqual(TEXT("nullptr 类查询 GetObjectPoolStats 返回全零"), Pool->GetObjectPoolStats(nullptr).TotalCount, 0);
    Pool->ClearObjectPool(nullptr);

    Pool->SetMaxObjectPoolCapacity(ObjClass, 1);
    Pool->PrewarmObjectPool(ObjClass, 3);
    TestEqual(TEXT("UObject Prewarm 触及上限 MaxIdleCount=1 后停止继续生成"), Pool->GetObjectPoolStats(ObjClass).IdleCount, 1);

    if (UGamePoolableTestObject* WillTrashIdle = Pool->AcquireObject<UGamePoolableTestObject>(ObjClass).GetValue()) {
        TestTrue(TEXT("归还即将标废的 UObject 至空闲池"), Pool->ReleaseObject(WillTrashIdle).IsSuccess());
        WillTrashIdle->MarkAsGarbage();
        const TGameStatusResult<UGamePoolableTestObject*> FreshAfterGarbageIdle =
            Pool->AcquireObject<UGamePoolableTestObject>(ObjClass);
        TestTrue(TEXT("跳过已标垃圾回收的空闲 UObject 并分配有效新实例"), FreshAfterGarbageIdle.IsSuccess() && IsValid(FreshAfterGarbageIdle.GetValue()));
        (void)Pool->ReleaseObject(FreshAfterGarbageIdle.GetValue());
    }

    Pool->PrewarmObjectPool(UTexture::StaticClass(), 1);
    TestTrue(
        TEXT("抽象 UObject 类 AcquireObject 返回 InvalidClass"),
        Pool->AcquireObject<UObject>(UTexture::StaticClass()).IsFailure()
    );

    if (UGamePoolableTestObject* SelfGarbageObj = Pool->AcquireObject<UGamePoolableTestObject>(ObjClass).GetValue()) {
        SelfGarbageObj->ReleaseCallback = [](UGamePoolableTestObject* Self) {
            Self->MarkAsGarbage();
            Self->ReleaseCallback = nullptr;
        };
        TestTrue(TEXT("OnReleaseToPool 期间标记 UObject 为垃圾安全返回 Success"), Pool->ReleaseObject(SelfGarbageObj).IsSuccess());
        TestEqual(TEXT("归还期失效 UObject 活跃数归零"), Pool->GetObjectPoolStats(ObjClass).ActiveCount, 0);
    }

    FPoolEvictionSettings QuickExpireCfg;
    QuickExpireCfg.bEnableEviction = true;
    QuickExpireCfg.IdleTimeToLiveSeconds = 0.0f;
    Pool->SetActorPoolEvictionSettings(AGamePoolableTestActor::StaticClass(), QuickExpireCfg);
    Pool->SetObjectPoolEvictionSettings(ObjClass, QuickExpireCfg);
    Pool->Prewarm(AGamePoolableTestActor::StaticClass(), 2);
    Pool->PrewarmObjectPool(ObjClass, 1);
    const int32 BoundedEvicted = Pool->ForceEvictExpired(1, FPlatformTime::Seconds() + 10.0);
    TestEqual(TEXT("总淘汰配额为 1 且 Actor 耗尽全部配额时安全退出"), BoundedEvicted, 1);

    Pool->ClearAllPools();
    return true;
}

#endif  // WITH_AUTOMATION_TESTS
