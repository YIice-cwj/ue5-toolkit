/**
 * @file FCachedConfigHandleTest.cpp
 * @brief 零哈希高性能配置句柄 TCachedConfigHandle 自动化测试
 */

#include "Config/TCachedConfigHandle.h"
#include "Config/FConfigRegistry.h"

#if WITH_AUTOMATION_TESTS

#include "Async/ParallelFor.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Tests/EnsureScope.h"

#include <atomic>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCachedConfigHandleBasicTest, "Game.Core.Config.CachedHandle.Basic",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 基础功能测试：未注册回退、延迟注册感知、运行时更新、类型转换与解引用
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FCachedConfigHandleBasicTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FConfigRegistry::ClearWorldRegistriesForTesting();
    FConfigRegistry& Registry = FConfigRegistry::Get();

    static const FName FloatKey(TEXT("UnitTest.CachedHandle.MoveSpeed"));
    static const FName VecKey(TEXT("UnitTest.CachedHandle.SpawnOffset"));

    TCachedConfigHandle<float> SpeedHandle(FloatKey, 300.0f);
    TestTrue(TEXT("句柄必须为有效有效键名状态"), SpeedHandle.IsValid());
    TestFalse(TEXT("未注册前句柄必须处于未绑定真实值状态"), SpeedHandle.IsBound());
    TestEqual(TEXT("未注册时必须返回指定的 Fallback 值"), SpeedHandle.Get(), 300.0f);
    TestEqual(TEXT("GetKey 必须返回正确的键名"), SpeedHandle.GetKey(), FloatKey);
    TestEqual(TEXT("GetFallback 必须返回指定的初始 Fallback"), SpeedHandle.GetFallback(), 300.0f);

    Registry.RegisterConfig<float>(FloatKey, 600.0f);
    TestTrue(TEXT("注册后句柄应感知到已绑定有效值"), SpeedHandle.IsBound());
    TestEqual(TEXT("注册后句柄应自同步为已注册值"), SpeedHandle.Get(), 600.0f);

    const ESetConfigResult SetResult = Registry.SetConfig<float>(FloatKey, 750.0f);
    TestEqual(TEXT("SetConfig 必须成功写入"), SetResult, ESetConfigResult::Applied);
    TestEqual(TEXT("SetConfig 后句柄必须更新为最新值"), SpeedHandle.Get(), 750.0f);

    const float DerefVal = *SpeedHandle;
    TestEqual(TEXT("解引用运算符必须返回当前有效值"), DerefVal, 750.0f);
    TestTrue(TEXT("相等运算符必须返回 true"), SpeedHandle == 750.0f);
    TestFalse(TEXT("不等运算符必须返回 false"), SpeedHandle != 750.0f);

    TCachedConfigHandle<FVector> VectorHandle(VecKey, FVector(10.0, 20.0, 30.0));
    TestEqual(TEXT("复合向量句柄初始应为 Fallback"), VectorHandle.Get(), FVector(10.0, 20.0, 30.0));
    Registry.RegisterConfig<FVector>(VecKey, FVector(100.0, 200.0, 300.0));
    TestEqual(TEXT("复合向量句柄注册后应更新"), VectorHandle.Get(), FVector(100.0, 200.0, 300.0));
    TestEqual(TEXT("箭头运算符直连访问成员 X"), VectorHandle->X, 100.0);
    TestEqual(TEXT("箭头运算符直连访问成员 Y"), VectorHandle->Y, 200.0);
    TestEqual(TEXT("箭头运算符直连访问成员 Z"), VectorHandle->Z, 300.0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCachedConfigHandleObserverAndCopyTest, "Game.Core.Config.CachedHandle.ObserverAndCopy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * @brief 进阶功能测试：自定义回调触发、句柄浅拷贝共享与生命周期隔离
 * @param Parameters 自动化框架参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FCachedConfigHandleObserverAndCopyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FConfigRegistry::ClearWorldRegistriesForTesting();
    FConfigRegistry& Registry = FConfigRegistry::Get();

    static const FName IntKey(TEXT("UnitTest.CachedHandle.PlayerLevel"));
    Registry.RegisterConfig<int32>(IntKey, 1);

    TCachedConfigHandle<int32> LevelHandle(IntKey, 0);
    TestTrue(TEXT("已注册键句柄构造时即处于绑定状态"), LevelHandle.IsBound());
    TestEqual(TEXT("已注册键句柄值必须为注册值"), LevelHandle.Get(), 1);

    int32 CallbackInvocations = 0;
    int32 LastObservedValue = 0;
    LevelHandle.SetOnChanged([&](int32 NewVal) {
        ++CallbackInvocations;
        LastObservedValue = NewVal;
    });

    Registry.SetConfig<int32>(IntKey, 5);
    TestEqual(TEXT("SetOnChanged 闭包必须被触发 1 次"), CallbackInvocations, 1);
    TestEqual(TEXT("通知值必须与新值一致"), LastObservedValue, 5);
    TestEqual(TEXT("句柄自身值必须更新"), LevelHandle.Get(), 5);

    TCachedConfigHandle<int32> LevelHandleCopy = LevelHandle;
    TestTrue(TEXT("拷贝副本同样有效"), LevelHandleCopy.IsValid());
    TestEqual(TEXT("拷贝副本值必须与源句柄一致"), LevelHandleCopy.Get(), 5);

    Registry.SetConfig<int32>(IntKey, 10);
    TestEqual(TEXT("源句柄必须更新为 10"), LevelHandle.Get(), 10);
    TestEqual(TEXT("共享内部状态的拷贝副本必须同步为 10"), LevelHandleCopy.Get(), 10);
    TestEqual(TEXT("共享回调闭包被触发第 2 次"), CallbackInvocations, 2);

    LevelHandle.Reset();
    TestFalse(TEXT("Reset 后句柄必须变为无效"), LevelHandle.IsValid());
    TestEqual(TEXT("Reset 后 Get 必须返回默认构造值"), LevelHandle.Get(), 0);

    static const FName ResetKey(TEXT("UnitTest.CachedHandle.ResetKey"));
    Registry.RegisterConfig<int32>(ResetKey, 88);
    LevelHandle.Reset(ResetKey, 0);
    TestTrue(TEXT("Reset 全参重置后句柄有效且绑定到新键"), LevelHandle.IsValid() && LevelHandle.IsBound());
    TestEqual(TEXT("Reset 全参重置后取新键值"), LevelHandle.Get(), 88);

    LevelHandle.Rebind(nullptr);
    TestTrue(TEXT("Rebind 重新绑定后依然有效"), LevelHandle.IsValid() && LevelHandle.IsBound());
    TestEqual(TEXT("Rebind 后取值正确"), LevelHandle.Get(), 88);

    TCachedConfigHandle<int32> LateBoundHandle;
    int32 LateCallbackHits = 0;
    int32 LateCallbackValue = 0;
    LateBoundHandle.SetOnChanged([&](int32 NewVal) {
        ++LateCallbackHits;
        LateCallbackValue = NewVal;
    });
    static const FName LateKeyA(TEXT("UnitTest.CachedHandle.LateKeyA"));
    static const FName LateKeyB(TEXT("UnitTest.CachedHandle.LateKeyB"));
    Registry.RegisterConfig<int32>(LateKeyA, 11);
    Registry.RegisterConfig<int32>(LateKeyB, 22);
    LateBoundHandle.Reset(LateKeyA, 0);
    Registry.SetConfig<int32>(LateKeyA, 33);
    TestEqual(TEXT("默认构造后先 SetOnChanged 再 Reset(Key) 回调生效"), LateCallbackHits, 1);
    TestEqual(TEXT("回调收到 LateKeyA 更新值 33"), LateCallbackValue, 33);

    LateBoundHandle.Reset(LateKeyB, 0);
    Registry.SetConfig<int32>(LateKeyB, 44);
    TestEqual(TEXT("已绑定句柄再次 Reset(NewKey) 后既有回调依然保留生效"), LateCallbackHits, 2);
    TestEqual(TEXT("回调收到 LateKeyB 更新值 44"), LateCallbackValue, 44);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCachedConfigHandleConcurrencyAndAtomicTest,
    "Game.Core.Config.CachedHandle.ConcurrencyAndAtomicFastPath",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证标量原子快路径与复合类型在并发读取、热更及 Reset(NewKey) 下的线程安全与旧键隔离
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FCachedConfigHandleConcurrencyAndAtomicTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FConfigRegistry::ClearWorldRegistriesForTesting();
    FConfigRegistry& Registry = FConfigRegistry::Get();

    static const FName KeyA(TEXT("UnitTest.CachedHandle.ConcurrentA"));
    static const FName KeyB(TEXT("UnitTest.CachedHandle.ConcurrentB"));
    static const FName StrKey(TEXT("UnitTest.CachedHandle.ConcurrentStr"));

    Registry.SetConfig<float>(KeyA, 10.0f);
    Registry.SetConfig<float>(KeyB, 20.0f);
    Registry.SetConfig<FString>(StrKey, TEXT("Alpha"));

    TCachedConfigHandle<float> ScalarHandle(KeyA, 0.0f);
    TCachedConfigHandle<FString> StringHandle(StrKey, TEXT("Fallback"));

    std::atomic<int32> ValidReads{0};
    ParallelFor(8, [&](int32 WorkerIndex) {
        if (WorkerIndex == 0) {
            for (int32 Iter = 0; Iter < 200; ++Iter) {
                Registry.SetConfig<float>(KeyA, static_cast<float>(Iter));
                Registry.SetConfig<float>(KeyB, static_cast<float>(1000 + Iter));
                ScalarHandle.Reset((Iter & 1) == 0 ? KeyA : KeyB, -1.0f);
                Registry.SetConfig<FString>(StrKey, (Iter & 1) == 0 ? TEXT("Alpha") : TEXT("Beta"));
            }
        } else {
            for (int32 Iter = 0; Iter < 500; ++Iter) {
                const float Val = ScalarHandle.Get();
                const FName Key = ScalarHandle.GetKey();
                const bool bValid = ScalarHandle.IsValid();
                const FString StrVal = StringHandle.Get();
                if (bValid && (Key == KeyA || Key == KeyB) && (Val >= 0.0f || Val == -1.0f) && !StrVal.IsEmpty()) {
                    ValidReads.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
    });

    TestEqual(TEXT("全部并发读者在 Reset 与热更交替期间均读到合法状态"), ValidReads.load(std::memory_order_acquire), 7 * 500);

    ScalarHandle.Reset(KeyB, 0.0f);
    Registry.SetConfig<float>(KeyB, 777.0f);
    Registry.SetConfig<float>(KeyA, 123.0f);
    TestEqual(TEXT("切换至 KeyB 后旧键 KeyA 的更新不会污染句柄值"), ScalarHandle.Get(), 777.0f);
    TestEqual(TEXT("GetKey 准确返回当前绑定键 KeyB"), ScalarHandle.GetKey(), KeyB);

    {
        TCachedConfigHandle<int32> DefaultUninit;
        TestFalse(TEXT("默认构造句柄 IsBound 为 false"), DefaultUninit.IsBound());
        TestEqual(TEXT("默认构造句柄 GetFallback 为 0"), DefaultUninit.GetFallback(), 0);
        DefaultUninit.Rebind(nullptr);
        TestFalse(TEXT("空状态句柄 Rebind(nullptr) 保持未绑定"), DefaultUninit.IsBound());

        const FName MoveSrcKey(TEXT("UnitTest.CachedHandle.MoveSrcKey"));
        Registry.RegisterConfig<int32>(MoveSrcKey, 9);
        TCachedConfigHandle<int32> MoveSrc(MoveSrcKey, 9);
        TCachedConfigHandle<int32> MoveDst(MoveTemp(MoveSrc));
        TestFalse(TEXT("被移动源句柄 IsBound 为 false"), MoveSrc.IsBound());
        TestFalse(TEXT("被移动源句柄 IsValid 为 false"), MoveSrc.IsValid());
        TestEqual(TEXT("被移动源句柄 GetKey 返回 NAME_None"), MoveSrc.GetKey(), NAME_None);
        TestEqual(TEXT("被移动源句柄 Get 返回默认值 0"), MoveSrc.Get(), 0);
        TestEqual(TEXT("被移动源句柄 GetFallback 返回默认值 0"), MoveSrc.GetFallback(), 0);
        MoveSrc.Reset();
        TestFalse(TEXT("空状态 Reset() 重建后仍未绑定"), MoveSrc.IsBound());
        TCachedConfigHandle<int32> ReboundAfterMove;
        TCachedConfigHandle<int32> BlankSrc(MoveSrcKey, 9);
        ReboundAfterMove = MoveTemp(BlankSrc);
        BlankSrc.SetOnChanged([](int32) {});
        BlankSrc.SetOnChanged(nullptr);
        TestFalse(TEXT("SetOnChanged(nullptr) 重建空状态后仍 IsValid 为 false"), BlankSrc.IsValid());
        MoveSrc.Reset(FName(TEXT("UnitTest.CachedHandle.ReallocatedAfterMove")), 88);
        TestTrue(TEXT("被移动句柄 Reset(Key) 自动重建内部状态并恢复 Valid"), MoveSrc.IsValid());
        TestFalse(TEXT("未注册键重建后 IsBound 仍为 false"), MoveSrc.IsBound());
        TestEqual(TEXT("重建后读取未注册键返回新回退值 88"), MoveSrc.Get(), 88);
        TestTrue(TEXT("Target句柄仍保留有效绑定状态"), MoveDst.IsBound());
        MoveSrc.Reset(NAME_None, 0);
        TestFalse(TEXT("Reset(NAME_None) 安全退化并清空状态"), MoveSrc.IsValid());

        bool bOldCallbackDestroyedOutsideLock = false;
        struct FDtorFlag {
            bool* FlagPtr = nullptr;
            FConfigRegistry* RegPtr = nullptr;
            ~FDtorFlag() {
                if (FlagPtr != nullptr && RegPtr != nullptr) {
                    RegPtr->GetConfig<float>(KeyA, 0.0f);
                    *FlagPtr = true;
                }
            }
        };
        TSharedPtr<FDtorFlag> SharedFlag = MakeShared<FDtorFlag>();
        SharedFlag->FlagPtr = &bOldCallbackDestroyedOutsideLock;
        SharedFlag->RegPtr = &Registry;
        ScalarHandle.SetOnChanged([SharedFlag](float) {});
        SharedFlag.Reset();
        ScalarHandle.SetOnChanged(nullptr);
        TestTrue(TEXT("SetOnChanged 替换回调时旧回调在锁外安全析构"), bOldCallbackDestroyedOutsideLock);

        TCachedConfigHandle<int32> NoneHandle(NAME_None, 77);
        TestFalse(TEXT("NAME_None 构造句柄保持 IsValid=false"), NoneHandle.IsValid());
        TestEqual(TEXT("NAME_None 构造句柄保留传入回退值 77"), NoneHandle.Get(), 77);
        TestEqual(TEXT("NAME_None 构造句柄 GetFallback 返回 77"), NoneHandle.GetFallback(), 77);

        const FName MismatchHandleKey(TEXT("UnitTest.CachedHandle.MismatchFloat"));
        Registry.RegisterConfig<float>(MismatchHandleKey, 2.5f);
        AddExpectedErrorPlain(TEXT("类型不匹配：已注册类型 float，本次期望类型 int32"), EAutomationExpectedErrorFlags::Contains, 1);
        FEnsureScope MismatchEnsure;
        TCachedConfigHandle<int32> MismatchedHandle(MismatchHandleKey, 55);
        TestEqual(TEXT("WatchAndSnapshot 单锁绑定错型键仅触发 1 次 ensure"), MismatchEnsure.GetCount(), 1);
        TestFalse(TEXT("错型句柄 IsBound 为 false"), MismatchedHandle.IsBound());
        TestEqual(TEXT("错型句柄返回自定义回退值 55"), MismatchedHandle.Get(), 55);
    }

    if (GEngine != nullptr) {
        UGameInstance* GiA = NewObject<UGameInstance>(GEngine);
        GiA->InitializeStandalone(FName(TEXT("CachedHandleWorldA")));
        UGameInstance* GiB = NewObject<UGameInstance>(GEngine);
        GiB->InitializeStandalone(FName(TEXT("CachedHandleWorldB")));

        UWorld* WorldA = GiA->GetWorld();
        UWorld* WorldB = GiB->GetWorld();
        if (WorldA != nullptr && WorldB != nullptr) {
            static const FName WorldIsoKey(TEXT("UnitTest.CachedHandle.WorldIsolation"));
            FConfigRegistry::Get(WorldA).RegisterConfig<int32>(WorldIsoKey, 10);
            FConfigRegistry::Get(WorldB).RegisterConfig<int32>(WorldIsoKey, 200);

            TCachedConfigHandle<int32> WorldHandle(WorldIsoKey, -1, WorldA);
            int32 WorldNotifyCount = 0;
            int32 LastWorldNotifyValue = 0;
            WorldHandle.SetOnChanged([&](int32 NewVal) {
                ++WorldNotifyCount;
                LastWorldNotifyValue = NewVal;
            });

            TestEqual(TEXT("绑定 WorldA 后初始值为 10"), WorldHandle.Get(), 10);
            FConfigRegistry::Get(WorldA).SetConfig<int32>(WorldIsoKey, 25);
            TestEqual(TEXT("WorldA 变更后句柄更新为 25"), WorldHandle.Get(), 25);
            TestEqual(TEXT("WorldA 回调计数为 1"), WorldNotifyCount, 1);

            WorldHandle.Rebind(WorldB);
            TestEqual(TEXT("Rebind(WorldB) 后句柄立即同步为 WorldB 值 200"), WorldHandle.Get(), 200);

            FConfigRegistry::Get(WorldA).SetConfig<int32>(WorldIsoKey, 999);
            TestEqual(TEXT("Rebind 至 WorldB 后旧世界 WorldA 修改不会污染当前句柄值"), WorldHandle.Get(), 200);
            TestEqual(TEXT("旧世界修改不触发已解绑旧回调"), WorldNotifyCount, 1);

            FConfigRegistry::Get(WorldB).SetConfig<int32>(WorldIsoKey, 350);
            TestEqual(TEXT("WorldB 修改正确触发新回调并更新为 350"), WorldHandle.Get(), 350);
            TestEqual(TEXT("WorldB 回调计数累加为 2"), WorldNotifyCount, 2);
            TestEqual(TEXT("最新回调收到 WorldB 值 350"), LastWorldNotifyValue, 350);
        }

        GiA->Shutdown();
        GiB->Shutdown();
    }

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
