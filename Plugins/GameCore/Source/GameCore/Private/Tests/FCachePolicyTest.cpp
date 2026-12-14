/**
 * @file FCachePolicyTest.cpp
 * @brief FCachePolicy 缓存策略配置解析与边界钳制单元测试
 */

#include "Cache/FCachePolicy.h"

#if WITH_AUTOMATION_TESTS

#include "Config/FConfigRegistry.h"
#include "Misc/AutomationTest.h"
#include "Tests/EnsureScope.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FCachePolicyResolveAndClampTest,
    "Game.Core.Cache.Policy.ResolveAndClamp",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 FCachePolicy::Resolve 对空域名、各策略枚举解析及负阈值/超限容量钳制的处理
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FCachePolicyResolveAndClampTest::RunTest([[maybe_unused]] const FString& Parameters) {
    {
        FEnsureScope NullDomainEnsure([](const FEnsureHandlerArgs& Args) {
            return FString(Args.Message).Contains(TEXT("FCachePolicy::Resolve"));
        });
        const FCachePolicy EmptyDomainPolicy = FCachePolicy::Resolve(NAME_None);
        TestEqual(TEXT("空域名触发 ensureMsgf 告警"), NullDomainEnsure.GetCount(), 1);
        TestEqual(TEXT("空域名回退为默认 Automatic 策略"), EmptyDomainPolicy, FCachePolicy());
    }

    FConfigRegistry& Registry = FConfigRegistry::Get();

    const FName AutomaticDomain(TEXT("UnitTestPolicyAutomatic"));
    Registry.SetConfig<FString>(FName(TEXT("Cache.UnitTestPolicyAutomatic.Strategy")), TEXT("automatic"));
    Registry.SetConfig<int64>(FName(TEXT("Cache.UnitTestPolicyAutomatic.LazyMinRows")), -10);
    Registry.SetConfig<int64>(FName(TEXT("Cache.UnitTestPolicyAutomatic.LruMinRows")), -5);
    Registry.SetConfig<int64>(FName(TEXT("Cache.UnitTestPolicyAutomatic.LruCapacity")), 0);
    const FCachePolicy AutoClamped = FCachePolicy::Resolve(AutomaticDomain);
    TestEqual(TEXT("automatic 字符串解析为 Automatic"), AutoClamped.Strategy, ECacheStrategy::Automatic);
    TestEqual(TEXT("负 LazyMinRows 钳制为 0"), AutoClamped.LazyMinRows, static_cast<int64>(0));
    TestEqual(TEXT("负 LruMinRows 钳制为 0"), AutoClamped.LruMinRows, static_cast<int64>(0));
    TestEqual(TEXT("过小 LruCapacity 钳制为 MinLruCapacity"), AutoClamped.GetClampedLruCapacity(), static_cast<int32>(FCachePolicy::MinLruCapacity));

    const FName UnknownDomain(TEXT("UnitTestPolicyUnknown"));
    Registry.SetConfig<FString>(FName(TEXT("Cache.UnitTestPolicyUnknown.Strategy")), TEXT("invalid_mode"));
    Registry.SetConfig<int64>(FName(TEXT("Cache.UnitTestPolicyUnknown.LruCapacity")), FCachePolicy::MaxLruCapacity + 5000);
    const FCachePolicy UnknownClamped = FCachePolicy::Resolve(UnknownDomain);
    TestEqual(TEXT("未知策略字符串警告后回退 Automatic"), UnknownClamped.Strategy, ECacheStrategy::Automatic);
    TestEqual(TEXT("过大 LruCapacity 钳制为 MaxLruCapacity"), UnknownClamped.GetClampedLruCapacity(), static_cast<int32>(FCachePolicy::MaxLruCapacity));

    const FName EagerDomain(TEXT("UnitTestPolicyEager"));
    Registry.SetConfig<FString>(FName(TEXT("Cache.UnitTestPolicyEager.Strategy")), TEXT("EAGER"));
    TestEqual(TEXT("大小写不敏感解析 Eager"), FCachePolicy::Resolve(EagerDomain).Strategy, ECacheStrategy::Eager);

    const FName LazyDomain(TEXT("UnitTestPolicyLazy"));
    Registry.SetConfig<FString>(FName(TEXT("Cache.UnitTestPolicyLazy.Strategy")), TEXT("lazy"));
    TestEqual(TEXT("解析 Lazy"), FCachePolicy::Resolve(LazyDomain).Strategy, ECacheStrategy::Lazy);

    const FName LruDomain(TEXT("UnitTestPolicyLru"));
    Registry.SetConfig<FString>(FName(TEXT("Cache.UnitTestPolicyLru.Strategy")), TEXT("lru"));
    TestEqual(TEXT("解析 Lru"), FCachePolicy::Resolve(LruDomain).Strategy, ECacheStrategy::Lru);

    const FName SingleNegLazyDomain(TEXT("UnitTestPolicySingleNegLazy"));
    Registry.SetConfig<int64>(FName(TEXT("Cache.UnitTestPolicySingleNegLazy.LazyMinRows")), -1);
    const FCachePolicy SingleNegLazy = FCachePolicy::Resolve(SingleNegLazyDomain);
    TestEqual(TEXT("仅 LazyMinRows 为负时钳制为 0"), SingleNegLazy.LazyMinRows, static_cast<int64>(0));

    const FName SingleNegLruDomain(TEXT("UnitTestPolicySingleNegLru"));
    Registry.SetConfig<int64>(FName(TEXT("Cache.UnitTestPolicySingleNegLru.LruMinRows")), -1);
    const FCachePolicy SingleNegLru = FCachePolicy::Resolve(SingleNegLruDomain);
    TestEqual(TEXT("仅 LruMinRows 为负时钳制为 0"), SingleNegLru.LruMinRows, static_cast<int64>(0));

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
