/**
 * @file GameCoreLogTest.cpp
 * @brief GameCore 统一日志宏与抑制前置短路语义自动化单元测试
 */

#include "Logging/GameCoreLog.h"

#if WITH_AUTOMATION_TESTS

#include "Async/Async.h"
#include "HAL/CriticalSection.h"
#include "Misc/AutomationTest.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/ScopeLock.h"
#include "Types/TCancelableScopeGuard.h"

#include <atomic>

namespace {

DEFINE_LOG_CATEGORY_STATIC(LogGameCoreLogMacroUnitCat, Log, All);

/**
 * @brief 测试专用日志捕获输出设备，拦截并统计命中关键字的日志行
 */
class FGameCoreLogCaptureDevice final : public FOutputDevice {
public:
    /**
     * @brief 构造并向全局 GLog 注册日志捕获设备
     * @param InKeyword 过滤匹配的子串关键字
     */
    explicit FGameCoreLogCaptureDevice(const TCHAR* InKeyword)
        : Keyword(InKeyword) {
        if (FOutputDeviceRedirector* Redirector = FOutputDeviceRedirector::Get()) {
            Redirector->AddOutputDevice(this);
        }
        FScopeLock ScopeLock(&CountLock);
        MatchedCount = 0;
    }

    /**
     * @brief 析构并从全局 GLog 安全注销
     */
    ~FGameCoreLogCaptureDevice() override {
        if (FOutputDeviceRedirector* Redirector = FOutputDeviceRedirector::Get()) {
            Redirector->RemoveOutputDevice(this);
        }
    }

    FGameCoreLogCaptureDevice(const FGameCoreLogCaptureDevice&) = delete;
    FGameCoreLogCaptureDevice& operator=(const FGameCoreLogCaptureDevice&) = delete;
    FGameCoreLogCaptureDevice(FGameCoreLogCaptureDevice&&) = delete;
    FGameCoreLogCaptureDevice& operator=(FGameCoreLogCaptureDevice&&) = delete;

    /**
     * @brief 拦截引擎日志并记录匹配行次数
     * @param V 日志文本
     * @param Verbosity 日志详细级别
     * @param Category 日志分类名
     */
    void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override {
        (void)Verbosity;
        if (V == nullptr || Category != LogGameCoreLogMacroUnitCat.GetCategoryName()) {
            return;
        }
        if (FCString::Strstr(V, *Keyword) != nullptr) {
            FScopeLock ScopeLock(&CountLock);
            ++MatchedCount;
        }
    }

    /**
     * @brief 声明支持多线程直通写入，防止日志重定向器缓冲延迟导致断言前未送达 Serialize
     * @return 始终返回 true
     */
    [[nodiscard]] bool CanBeUsedOnMultipleThreads() const override {
        return true;
    }

    /**
     * @brief 读取当前捕获到的匹配日志条数
     * @return 匹配条数
     */
    [[nodiscard]] int32 GetCount() const {
        FScopeLock ScopeLock(&CountLock);
        return MatchedCount;
    }

private:
    FString Keyword;
    mutable FCriticalSection CountLock;
    int32 MatchedCount = 0;
};

}  // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameCoreLogMacrosTest,
    "Game.Core.Logging.Macros",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证 GAMECORE_LOG / GAMECORE_LOG_ONCE / GAMECORE_LOG_THROTTLE 宏的 TTAS 去重、抑制前置短路与限频消费
 * @param Parameters 自动化测试参数（未使用）
 * @return 全部断言通过返回 true
 */
bool FGameCoreLogMacrosTest::RunTest([[maybe_unused]] const FString& Parameters) {
    const auto VerbosityRestoreGuard = MakeCancelableScopeGuard([]() {
        LogGameCoreLogMacroUnitCat.SetVerbosity(ELogVerbosity::Log);
    });

    {
        FGameCoreLogCaptureDevice BasicCapture(TEXT("CoreLogBasicMarker"));
        GAMECORE_LOG(LogGameCoreLogMacroUnitCat, Log, TEXT("CoreLogBasicMarker_%d"), 1);
        TestEqual(TEXT("GAMECORE_LOG 正常输出 1 条日志"), BasicCapture.GetCount(), 1);
    }

    {
        FGameCoreLogCaptureDevice SuppressedOnceCapture(TEXT("CoreLogOnceRecoverMarker"));
        LogGameCoreLogMacroUnitCat.SetVerbosity(ELogVerbosity::Error);

        for (int32 Index = 0; Index < 4; ++Index) {
            GAMECORE_LOG_ONCE(LogGameCoreLogMacroUnitCat, Warning, TEXT("CoreLogOnceRecoverMarker"));
        }
        TestEqual(TEXT("分类被抑制期间 GAMECORE_LOG_ONCE 不输出且不消耗单次标记"), SuppressedOnceCapture.GetCount(), 0);

        LogGameCoreLogMacroUnitCat.SetVerbosity(ELogVerbosity::Log);
        for (int32 Index = 0; Index < 4; ++Index) {
            GAMECORE_LOG_ONCE(LogGameCoreLogMacroUnitCat, Warning, TEXT("CoreLogOnceRecoverMarker"));
        }
        TestEqual(TEXT("解除抑制后 GAMECORE_LOG_ONCE 成功补打 1 次并锁定后续调用"), SuppressedOnceCapture.GetCount(), 1);
    }

    {
        FGameCoreLogCaptureDevice ThrottleCapture(TEXT("CoreLogThrottleMarker"));
        LogGameCoreLogMacroUnitCat.SetVerbosity(ELogVerbosity::Error);
        GAMECORE_LOG_THROTTLE(LogGameCoreLogMacroUnitCat, Warning, 60.0, TEXT("CoreLogThrottleMarker"));
        TestEqual(TEXT("分类被抑制期间 GAMECORE_LOG_THROTTLE 不触发也不消费窗口"), ThrottleCapture.GetCount(), 0);

        LogGameCoreLogMacroUnitCat.SetVerbosity(ELogVerbosity::Log);
        for (int32 Index = 0; Index < 5; ++Index) {
            GAMECORE_LOG_THROTTLE(LogGameCoreLogMacroUnitCat, Warning, 60.0, TEXT("CoreLogThrottleMarker"));
        }
        TestEqual(TEXT("解除抑制后 60 秒窗口内 GAMECORE_LOG_THROTTLE 仅输出 1 次"), ThrottleCapture.GetCount(), 1);
    }

    {
        std::atomic<bool> ConcurrentFlag{false};
        std::atomic<int32> OnceWinCount{0};
        TArray<TFuture<void>> Futures;
        Futures.Reserve(8);
        for (int32 Worker = 0; Worker < 8; ++Worker) {
            Futures.Add(Async(EAsyncExecution::ThreadPool, [&ConcurrentFlag, &OnceWinCount]() {
                for (int32 Iter = 0; Iter < 32; ++Iter) {
                    if (Game::Core::Log::Private::TryConsumeOnce(ConcurrentFlag)) {
                        OnceWinCount.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }));
        }
        for (TFuture<void>& Future : Futures) {
            Future.Wait();
        }
        TestEqual(TEXT("TTAS TryConsumeOnce 并发下严格仅有 1 个胜出者"), OnceWinCount.load(), 1);

        std::atomic<double> LastTime{-1.0e9};
        TestTrue(TEXT("TryConsumeThrottleAt 首次时间戳允许输出"), Game::Core::Log::Private::TryConsumeThrottleAt(LastTime, 100.0, 5.0));
        TestFalse(TEXT("TryConsumeThrottleAt 间隔不足拒绝输出"), Game::Core::Log::Private::TryConsumeThrottleAt(LastTime, 104.9, 5.0));
        TestTrue(TEXT("TryConsumeThrottleAt 到达间隔后再次允许输出"), Game::Core::Log::Private::TryConsumeThrottleAt(LastTime, 105.0, 5.0));
        TestTrue(TEXT("TryConsumeThrottle 默认时钟首次触发返回 true"), Game::Core::Log::Private::TryConsumeThrottle(LastTime, 0.0));
    }

    return true;
}

#endif  // WITH_AUTOMATION_TESTS
