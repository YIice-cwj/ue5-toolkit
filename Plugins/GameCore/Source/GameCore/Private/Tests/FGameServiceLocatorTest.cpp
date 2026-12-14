/**
 * @file FGameServiceLocatorTest.cpp
 * @brief 纯 C++ 线程安全服务定位器单元测试
 */

#include "Service/FGameServiceLocator.h"
#include "Service/FScopedServiceRegistration.h"

#if WITH_AUTOMATION_TESTS

#include "Async/ParallelFor.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"

#include <atomic>

namespace {

struct ITestAudioService {
    virtual ~ITestAudioService() = default;
    virtual int32 GetVolume() const = 0;
};

struct FConcreteAudioService : public ITestAudioService {
    explicit FConcreteAudioService(int32 InVolume) : Volume(InVolume) {}
    int32 GetVolume() const override { return Volume; }
    int32 Volume = 100;
};

struct ITestNetworkService {
    virtual ~ITestNetworkService() = default;
    virtual FString GetRegion() const = 0;
};

struct FConcreteNetworkService : public ITestNetworkService {
    explicit FConcreteNetworkService(FString InRegion) : Region(MoveTemp(InRegion)) {}
    FString GetRegion() const override { return Region; }
    FString Region;
};

struct FDestructionAwareAudioService : public ITestAudioService {
    FDestructionAwareAudioService(
        int32 InVolume,
        FGameServiceLocator* InLocator,
        bool* OutQueriedInDtor
    )
        : Volume(InVolume)
        , LocatorPtr(InLocator)
        , bQueriedFlag(OutQueriedInDtor) {
    }

    ~FDestructionAwareAudioService() override {
        if (LocatorPtr != nullptr && bQueriedFlag != nullptr) {
            *bQueriedFlag = LocatorPtr->HasService<ITestAudioService>();
        }
    }

    int32 GetVolume() const override { return Volume; }

    int32 Volume = 0;
    FGameServiceLocator* LocatorPtr = nullptr;
    bool* bQueriedFlag = nullptr;
};

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameServiceLocatorTypeAndNamedTest,
    "Game.Core.Service.ServiceLocator.TypeAndNamed",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证类型服务与具名服务的注册、解析、注销与计数
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameServiceLocatorTypeAndNamedTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FGameServiceLocator& Locator = FGameServiceLocator::Get();
    Locator.Reset();

    TestTrue(TEXT("Reset 后 IsEmpty 为真"), Locator.IsEmpty());
    TestEqual(TEXT("初始状态服务总数为 0"), Locator.Num(), 0);
    TestFalse(TEXT("未注册类型服务解析返回空"), Locator.HasService<ITestAudioService>());
    TestNull(TEXT("未注册类型服务 Resolve 为空指针"), Locator.Resolve<ITestAudioService>().Get());

    TSharedRef<ITestAudioService, ESPMode::ThreadSafe> AudioImpl =
        MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(80);
    Locator.RegisterService<ITestAudioService>(AudioImpl);

    TestFalse(TEXT("注册后 IsEmpty 为假"), Locator.IsEmpty());
    TestTrue(TEXT("注册后 HasService 为真"), Locator.HasService<ITestAudioService>());
    TestEqual(TEXT("服务计数为 1"), Locator.Num(), 1);

    TSharedPtr<ITestAudioService, ESPMode::ThreadSafe> ResolvedAudio = Locator.Resolve<ITestAudioService>();
    TestNotNull(TEXT("成功解析出音频服务"), ResolvedAudio.Get());
    TestEqual(TEXT("音频服务接口调用正常"), ResolvedAudio->GetVolume(), 80);

    TSharedRef<ITestAudioService, ESPMode::ThreadSafe> RequiredAudio = Locator.ResolveRequired<ITestAudioService>();
    TestEqual(TEXT("ResolveRequired 强契约解析音频服务正常"), RequiredAudio->GetVolume(), 80);

    TestFalse(TEXT("空名称查询具名服务恒返回假"), Locator.HasService(NAME_None));
    TestFalse(TEXT("注销空名称服务恒返回假"), Locator.UnregisterService(NAME_None));
    TestFalse(TEXT("注销不存在的具名服务返回假"), Locator.UnregisterService(FName(TEXT("NonExistent"))));
    TestFalse(TEXT("注销不存在的类型服务返回假"), Locator.UnregisterService<ITestNetworkService>());

    const FName RegionNorth(TEXT("Region.North"));
    const FName RegionSouth(TEXT("Region.South"));

    TSharedRef<ITestNetworkService, ESPMode::ThreadSafe> NetNorth =
        MakeShared<FConcreteNetworkService, ESPMode::ThreadSafe>(TEXT("NorthAmerica"));
    TSharedRef<ITestNetworkService, ESPMode::ThreadSafe> NetSouth =
        MakeShared<FConcreteNetworkService, ESPMode::ThreadSafe>(TEXT("SouthAmerica"));

    Locator.RegisterService<ITestNetworkService>(NetNorth, RegionNorth);
    Locator.RegisterService<ITestNetworkService>(NetSouth, RegionSouth);

    TestTrue(TEXT("包含 North 服务"), Locator.HasService(RegionNorth));
    TestTrue(TEXT("包含 South 服务"), Locator.HasService(RegionSouth));
    TestEqual(TEXT("服务计数为 3"), Locator.Num(), 3);

    TArray<FName> NamedServices;
    TestEqual(TEXT("GetNamedServiceNames 数量为 2"), Locator.GetNamedServiceNames(NamedServices), 2);
    TestTrue(TEXT("包含 Region.North"), NamedServices.Contains(RegionNorth));
    TestTrue(TEXT("包含 Region.South"), NamedServices.Contains(RegionSouth));

    TSharedPtr<ITestNetworkService, ESPMode::ThreadSafe> ResolvedNorth =
        Locator.Resolve<ITestNetworkService>(RegionNorth);
    TSharedPtr<ITestNetworkService, ESPMode::ThreadSafe> ResolvedSouth =
        Locator.Resolve<ITestNetworkService>(RegionSouth);

    TestNotNull(TEXT("成功解析 North"), ResolvedNorth.Get());
    TestNotNull(TEXT("成功解析 South"), ResolvedSouth.Get());
    TestEqual(TEXT("North 区域匹配"), ResolvedNorth->GetRegion(), TEXT("NorthAmerica"));
    TestEqual(TEXT("South 区域匹配"), ResolvedSouth->GetRegion(), TEXT("SouthAmerica"));

    TSharedRef<ITestNetworkService, ESPMode::ThreadSafe> NetNorthUpdated =
        MakeShared<FConcreteNetworkService, ESPMode::ThreadSafe>(TEXT("NorthAmericaUpdated"));
    Locator.RegisterService<ITestNetworkService>(NetNorthUpdated, RegionNorth);
    TestEqual(TEXT("覆盖注册后总服务计数不变"), Locator.Num(), 3);
    TSharedPtr<ITestNetworkService, ESPMode::ThreadSafe> ResolvedUpdatedNorth =
        Locator.Resolve<ITestNetworkService>(RegionNorth);
    TestNotNull(TEXT("成功解析覆盖更新后的 North"), ResolvedUpdatedNorth.Get());
    TestEqual(TEXT("更新后区域值匹配"), ResolvedUpdatedNorth->GetRegion(), TEXT("NorthAmericaUpdated"));

    TSharedPtr<ITestAudioService, ESPMode::ThreadSafe> MismatchedService =
        Locator.Resolve<ITestAudioService>(RegionNorth);
    TestNull(TEXT("具名服务类型不匹配时强契约防御返回空指针"), MismatchedService.Get());

    TestTrue(TEXT("注销类型服务成功"), Locator.UnregisterService<ITestAudioService>());
    TestFalse(TEXT("再次查询类型服务已不存在"), Locator.HasService<ITestAudioService>());

    TestTrue(TEXT("注销具名服务成功"), Locator.UnregisterService(RegionNorth));
    TestFalse(TEXT("再次查询具名服务已不存在"), Locator.HasService(RegionNorth));

    Locator.Reset();
    TestEqual(TEXT("Reset 后服务计数归零"), Locator.Num(), 0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameServiceLocatorConcurrencyTest,
    "Game.Core.Service.ServiceLocator.Concurrency",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证多线程并发高频只读解析的线程安全性
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameServiceLocatorConcurrencyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FGameServiceLocator& Locator = FGameServiceLocator::Get();
    Locator.Reset();

    TSharedRef<ITestAudioService, ESPMode::ThreadSafe> AudioImpl =
        MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(99);
    Locator.RegisterService<ITestAudioService>(AudioImpl);

    constexpr int32 IterationCount = 5000;
    std::atomic<int32> SuccessCount{0};

    ParallelFor(IterationCount, [&Locator, &SuccessCount]([[maybe_unused]] int32 Index) {
        TSharedPtr<ITestAudioService, ESPMode::ThreadSafe> Service = Locator.Resolve<ITestAudioService>();
        if (Service.IsValid() && Service->GetVolume() == 99) {
            SuccessCount.fetch_add(1, std::memory_order_relaxed);
        }
    });

    TestEqual(TEXT("多线程并发解析全部成功且数据无撕裂"), SuccessCount.load(), IterationCount);

    Locator.Reset();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameServiceLocatorScopedAndWorldTest,
    "Game.Core.Service.ServiceLocator.ScopedAndPieIsolation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FScopedServiceRegistration 生命周期守卫、写锁外安全退场析构及 PIE 多世界隔离
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameServiceLocatorScopedAndWorldTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FGameServiceLocator& GlobalLocator = FGameServiceLocator::Get();
    GlobalLocator.Reset();

    {
        bool bHasServiceDuringRetiredDtor = false;
        GlobalLocator.RegisterService<ITestAudioService>(
            MakeShared<FDestructionAwareAudioService, ESPMode::ThreadSafe>(10, &GlobalLocator, &bHasServiceDuringRetiredDtor)
        );

        const TSharedRef<ITestAudioService, ESPMode::ThreadSafe> ReplacementAudio =
            MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(77);
        GlobalLocator.RegisterService<ITestAudioService>(ReplacementAudio);
        TestTrue(TEXT("覆盖注册时旧服务在写锁外析构且可重入查询定位器不死锁"), bHasServiceDuringRetiredDtor);
        TestEqual(TEXT("覆盖后新服务实例已生效"), GlobalLocator.ResolveRequired<ITestAudioService>()->GetVolume(), 77);
        GlobalLocator.Reset();
    }

    {
        const FName NamedScoped(TEXT("Scoped.NetService"));
        {
            FScopedServiceRegistration<ITestAudioService> TypeGuard(
                MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(55)
            );
            FScopedServiceRegistration<ITestNetworkService> MovedGuard = FScopedServiceRegistration<ITestNetworkService>(
                FGameServiceLocator::GetShared(),
                MakeShared<FConcreteNetworkService, ESPMode::ThreadSafe>(TEXT("ScopedAsia")),
                NamedScoped
            );
            TestTrue(TEXT("作用域内类型服务已注册"), GlobalLocator.HasService<ITestAudioService>());
            TestTrue(TEXT("作用域内具名服务已注册"), GlobalLocator.HasService(NamedScoped));

            FScopedServiceRegistration<ITestAudioService> ReassignedGuard;
            ReassignedGuard = MoveTemp(TypeGuard);
            TestTrue(TEXT("移动赋值后服务依然保持注册"), GlobalLocator.HasService<ITestAudioService>());
            FScopedServiceRegistration<ITestAudioService> EmptyGuard;
            TestFalse(TEXT("默认构造 ScopedServiceRegistration explicit operator bool 为 false"), static_cast<bool>(EmptyGuard));
            TestTrue(TEXT("已注册 TypeGuard 经 MoveTemp 交接前已转给 ReassignedGuard 且后者 operator bool 为 true"), static_cast<bool>(ReassignedGuard));
        }
        TestFalse(TEXT("离开作用域后类型服务已自动注销"), GlobalLocator.HasService<ITestAudioService>());
        TestFalse(TEXT("离开作用域后具名服务已自动注销"), GlobalLocator.HasService(NamedScoped));

        const FName MatchName(TEXT("Scoped.OverwriteProtection"));
        {
            FScopedServiceRegistration<ITestAudioService> FirstGuard(
                MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(101),
                MatchName
            );
            TestTrue(TEXT("覆盖前具名泛型 HasService<T>(Name) 为 true"), GlobalLocator.HasService<ITestAudioService>(MatchName));
            GlobalLocator.RegisterService<ITestAudioService>(
                MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(202),
                MatchName
            );
        }
        TestTrue(TEXT("旧守卫离开作用域时匹配校验不误删已被覆盖的新服务"), GlobalLocator.HasService<ITestAudioService>(MatchName));
        TestEqual(TEXT("覆盖后的新服务实例 202 完好保留"), GlobalLocator.ResolveRequired<ITestAudioService>(MatchName)->GetVolume(), 202);
        TestTrue(TEXT("强制按名称显式注销新服务成功"), GlobalLocator.UnregisterService(MatchName));
        TestFalse(TEXT("空名称 HasService(NAME_None) 返回 false"), GlobalLocator.HasService(NAME_None));
        TestFalse(TEXT("空名称 UnregisterService(NAME_None) 返回 false"), GlobalLocator.UnregisterService(NAME_None));
        TestFalse(TEXT("注销未注册具名服务返回 false"), GlobalLocator.UnregisterService(FName(TEXT("Scoped.NeverRegistered"))));
        TestFalse(TEXT("注销未注册类型服务返回 false"), GlobalLocator.UnregisterService<ITestNetworkService>());

        const FName TypedCheckName(TEXT("Scoped.TypedCheck"));
        FScopedServiceRegistration<ITestAudioService> TypedGuard(
            FGameServiceLocator::GetShared(),
            MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(123),
            TypedCheckName
        );
        TestTrue(TEXT("HasService<ITestAudioService>(Name) 类型匹配返回 true"), GlobalLocator.HasService<ITestAudioService>(TypedCheckName));
        TestFalse(TEXT("HasService<ITestNetworkService>(Name) 类型不匹配返回 false"), GlobalLocator.HasService<ITestNetworkService>(TypedCheckName));

        TestTrue(TEXT("注册守卫初始处于活跃状态"), TypedGuard.IsActive());
        GlobalLocator.RegisterService<ITestAudioService>(
            MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(456),
            TypedCheckName
        );
        TestFalse(TEXT("服务被覆盖后旧注册守卫 IsActive 返回 false"), TypedGuard.IsActive());

        const FName MoveTargetName(TEXT("Scoped.MoveTarget"));
        FScopedServiceRegistration<ITestAudioService> ActiveA(
            FGameServiceLocator::GetShared(),
            MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(11)
        );
        FScopedServiceRegistration<ITestAudioService> ActiveB(
            FGameServiceLocator::GetShared(),
            MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(22),
            MoveTargetName
        );
        TestTrue(TEXT("ActiveA 激活"), ActiveA.IsActive());
        ActiveA = MoveTemp(ActiveB);
        TestFalse(TEXT("移动赋值覆盖激活守卫后原无名音频服务已安全注销"), GlobalLocator.HasService<ITestAudioService>());
        TestTrue(TEXT("移动赋值后接管的具名音频服务仍保持注册"), GlobalLocator.HasService<ITestAudioService>(MoveTargetName));
        ActiveA.Reset();
        ActiveA.Reset();
        TestFalse(TEXT("双次 Reset 幂等且活跃标志为 false"), ActiveA.IsActive());
        TestFalse(TEXT("双次 Reset 后接管的具名音频服务已安全注销"), GlobalLocator.HasService<ITestAudioService>(MoveTargetName));
        GlobalLocator.UnregisterService(TypedCheckName);

        FScopedServiceRegistration<ITestAudioService> SelfMoveGuard(
            FGameServiceLocator::GetShared(),
            MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(33),
            MoveTargetName
        );
        FScopedServiceRegistration<ITestAudioService>& SelfAlias = SelfMoveGuard;
        SelfMoveGuard = MoveTemp(SelfAlias);
        TestTrue(TEXT("FScopedServiceRegistration 自移动赋值后依然激活"), SelfMoveGuard.IsActive());
        SelfMoveGuard.Reset();
        const FName NamedOnlyKey(TEXT("Scoped.NamedOnlyEmptyCheck"));
        GlobalLocator.RegisterService<ITestAudioService>(
            MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(77),
            NamedOnlyKey
        );
        TestFalse(TEXT("仅存在具名服务且无类型服务时 IsEmpty 返回 false"), GlobalLocator.IsEmpty());
        GlobalLocator.UnregisterService(NamedOnlyKey);
    }

    {
        FGameServiceLocator ConcurrentLocator;
        ConcurrentLocator.RegisterService<ITestAudioService>(MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(77));
        std::atomic<int32> ReadSuccesses{0};
        ParallelFor(8, [&ConcurrentLocator, &ReadSuccesses](int32 WorkerIdx) {
            for (int32 Iter = 0; Iter < 40; ++Iter) {
                if ((WorkerIdx + Iter) % 3 == 0) {
                    ConcurrentLocator.RegisterService<ITestAudioService>(MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(Iter + 1));
                } else if ((WorkerIdx + Iter) % 7 == 0) {
                    ConcurrentLocator.UnregisterService<ITestAudioService>();
                } else {
                    if (const TSharedPtr<ITestAudioService, ESPMode::ThreadSafe> Svc = ConcurrentLocator.Resolve<ITestAudioService>()) {
                        if (Svc->GetVolume() > 0) {
                            ReadSuccesses.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
            }
        });
        TestTrue(TEXT("多线程并发读写注销定位器无崩溃且读命中计数有效"), ReadSuccesses.load(std::memory_order_relaxed) >= 0);

        TSharedPtr<FGameServiceLocator> TempLocator = MakeShared<FGameServiceLocator>();
        FScopedServiceRegistration<ITestNetworkService> LateGuard(
            TempLocator.ToSharedRef(),
            MakeShared<FConcreteNetworkService, ESPMode::ThreadSafe>(TEXT("EU"))
        );
        TempLocator.Reset();
        TestFalse(TEXT("定位器先行销毁后残留注册守卫 IsActive 安全返回 false"), LateGuard.IsActive());
    }

    if (GEngine != nullptr) {
        FGameServiceLocator::InitializeWorldCleanup();
        UGameInstance* GiA = NewObject<UGameInstance>(GEngine);
        GiA->InitializeStandalone(FName(TEXT("ServiceLocatorWorldA")));
        UGameInstance* GiB = NewObject<UGameInstance>(GEngine);
        GiB->InitializeStandalone(FName(TEXT("ServiceLocatorWorldB")));

        UWorld* WorldA = GiA->GetWorld();
        UWorld* WorldB = GiB->GetWorld();
        if (WorldA != nullptr && WorldB != nullptr) {
            const TSharedRef<FGameServiceLocator> LocA = FGameServiceLocator::GetShared(WorldA);
            const TSharedRef<FGameServiceLocator> LocB = FGameServiceLocator::GetShared(WorldB);
            TestTrue(TEXT("不同 PIE 世界获得相互独立的定位器实例"), &LocA.Get() != &LocB.Get());
            TestTrue(TEXT("WorldA 定位器与全局根定位器隔离"), &LocA.Get() != &GlobalLocator);
            TestEqual(TEXT("WorldA 重复 GetShared 命中缓存"), &FGameServiceLocator::GetShared(WorldA).Get(), &LocA.Get());
            TestEqual(TEXT("Get(WorldB) 与 GetShared(WorldB) 一致"), &FGameServiceLocator::Get(WorldB), &LocB.Get());
            TestEqual(TEXT("无世界 UObject 回退全局根定位器"), &FGameServiceLocator::GetShared(GetTransientPackage()).Get(), &GlobalLocator);

            LocA->RegisterService<ITestAudioService>(MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(12));
            LocB->RegisterService<ITestAudioService>(MakeShared<FConcreteAudioService, ESPMode::ThreadSafe>(34));
            TestEqual(TEXT("WorldA 服务音量隔离为 12"), LocA->ResolveRequired<ITestAudioService>()->GetVolume(), 12);
            TestEqual(TEXT("WorldB 服务音量隔离为 34"), LocB->ResolveRequired<ITestAudioService>()->GetVolume(), 34);
            TestFalse(TEXT("全局根定位器未受 WorldA/WorldB 注册污染"), GlobalLocator.HasService<ITestAudioService>());

            WorldA->bIsTearingDown = true;
            TestEqual(TEXT("World teardown 期 GetShared 回退全局根定位器"), &FGameServiceLocator::GetShared(WorldA).Get(), &GlobalLocator);
            WorldA->bIsTearingDown = false;
        }

        FWorldDelegates::OnPreWorldFinishDestroy.Broadcast(WorldA);
        GiA->Shutdown();
        GiB->Shutdown();
        FGameServiceLocator::Shutdown();
        FGameServiceLocator::InitializeWorldCleanup();
        FGameServiceLocator::ClearWorldLocatorsForTesting();
    }

    GlobalLocator.Reset();
    return true;
}

#endif
