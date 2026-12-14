/**
 * @file GameCoreLog.h
 * @brief GameCore 底座模块统一日志分类声明与编译期受控日志宏
 */

#pragma once

#include "CoreMinimal.h"
#include "HAL/PlatformTime.h"
#include "Logging/LogMacros.h"

#include <atomic>

#include "Config/GameCompileSwitches.h"

GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCore, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreAsync, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreConfig, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreCache, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreListener, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreService, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreState, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreDeterminism, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreRandom, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreContainers, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreMemory, Log, All);

namespace Game::Core::Log::Private {

/**
 * @brief 判断指定日志分类在给定详细级别下是否处于抑制状态
 * @param Category 日志分类对象引用
 * @param Verbosity 目标日志详细级别
 * @return 当前被抑制不输出时返回 true
 */
[[nodiscard]] FORCEINLINE bool IsCategorySuppressed(
    const ::FLogCategoryBase& Category,
    ::ELogVerbosity::Type Verbosity
) noexcept {
    return Category.IsSuppressed(Verbosity);
}

#if NO_LOGGING
/**
 * @brief 无日志构建下的静态分类抑制判定重载（恒返回抑制）
 * @param Category 无日志空分类占位
 * @param Verbosity 目标详细级别
 * @return 恒返回 true
 */
[[nodiscard]] FORCEINLINE bool IsCategorySuppressed(
    const ::FNoLoggingCategory& Category,
    ::ELogVerbosity::Type Verbosity
) noexcept {
    (void)Category;
    (void)Verbosity;
    return true;
}
#endif

/**
 * @brief 读优先 TTAS 无锁单次消费辅助函数（热路径仅执行非写原子加载，零缓存行抖动）
 * @param InOutHasLogged 调用点静态单次触发标志
 * @return 仅首个未抑制胜出线程返回 true，其余全部返回 false
 */
[[nodiscard]] FORCEINLINE bool TryConsumeOnce(std::atomic<bool>& InOutHasLogged) noexcept {
    if (LIKELY(InOutHasLogged.load(std::memory_order_relaxed))) {
        return false;
    }
    return !InOutHasLogged.exchange(true, std::memory_order_relaxed);
}

/**
 * @brief 基于显式时间戳的 CAS 无锁限频消费辅助函数（兼顾确定性测试与节流热路径）
 * @param InOutLastLogTime 调用点静态上次输出时间戳（秒）
 * @param CurrentSeconds 当前时间戳（秒）
 * @param IntervalSeconds 最小输出时间间隔（秒）
 * @return 到达时间窗口且 CAS 胜出返回 true，否则返回 false
 */
[[nodiscard]] FORCEINLINE bool TryConsumeThrottleAt(
    std::atomic<double>& InOutLastLogTime,
    double CurrentSeconds,
    double IntervalSeconds
) noexcept {
    double LastSeconds = InOutLastLogTime.load(std::memory_order_relaxed);
    if (LIKELY((CurrentSeconds - LastSeconds) < IntervalSeconds)) {
        return false;
    }
    return InOutLastLogTime.compare_exchange_strong(LastSeconds, CurrentSeconds, std::memory_order_relaxed);
}

/**
 * @brief 基于平台高精度时钟的 CAS 无锁限频消费辅助函数
 * @param InOutLastLogTime 调用点静态上次输出时间戳（秒）
 * @param IntervalSeconds 最小输出时间间隔（秒）
 * @return 到达时间窗口且 CAS 胜出返回 true，否则返回 false
 */
[[nodiscard]] FORCEINLINE bool TryConsumeThrottle(
    std::atomic<double>& InOutLastLogTime,
    double IntervalSeconds
) noexcept {
    return TryConsumeThrottleAt(InOutLastLogTime, FPlatformTime::Seconds(), IntervalSeconds);
}

}  // namespace Game::Core::Log::Private

/**
 * @brief 编译期受控的 GameCore 统一日志输出宏（受 Game::Config::bEnableLog 零开销裁剪）
 * @param CategoryName 日志分类名（如 LogGameCoreAsync）
 * @param Verbosity 日志详细级别（如 Log, Warning, Error, Verbose）
 * @param Format 格式化文本字符串
 */
#define GAMECORE_LOG(CategoryName, Verbosity, Format, ...) \
    do { \
        if constexpr (::Game::Config::bEnableLog) { \
            UE_LOG(CategoryName, Verbosity, Format, ##__VA_ARGS__); \
        } \
    } while (false)

/**
 * @brief 编译期受控的单次日志宏（先判分类抑制再读优先 TTAS 消费，热路径零写抖动且抑制解除后不丢首次日志）
 * @param CategoryName 日志分类名
 * @param Verbosity 日志详细级别
 * @param Format 格式化文本字符串
 */
#define GAMECORE_LOG_ONCE(CategoryName, Verbosity, Format, ...) \
    do { \
        if constexpr (::Game::Config::bEnableLog) { \
            static std::atomic<bool> bGameCoreLogPrivateOnce{false}; \
            if (!::Game::Core::Log::Private::IsCategorySuppressed(CategoryName, ::ELogVerbosity::Verbosity) \
                && UNLIKELY(::Game::Core::Log::Private::TryConsumeOnce(bGameCoreLogPrivateOnce))) { \
                UE_LOG(CategoryName, Verbosity, Format, ##__VA_ARGS__); \
            } \
        } \
    } while (false)

/**
 * @brief 编译期受控的节流日志宏（抑制分类前置短路，零时钟与零 CAS 开销）
 * @param CategoryName 日志分类名
 * @param Verbosity 日志详细级别
 * @param IntervalSeconds 最小输出时间间隔（秒）
 * @param Format 格式化文本字符串
 */
#define GAMECORE_LOG_THROTTLE(CategoryName, Verbosity, IntervalSeconds, Format, ...) \
    do { \
        if constexpr (::Game::Config::bEnableLog) { \
            static std::atomic<double> GameCoreLogPrivateLastSec{-1.0e9}; \
            if (!::Game::Core::Log::Private::IsCategorySuppressed(CategoryName, ::ELogVerbosity::Verbosity) \
                && UNLIKELY(::Game::Core::Log::Private::TryConsumeThrottle( \
                    GameCoreLogPrivateLastSec, static_cast<double>(IntervalSeconds)))) { \
                UE_LOG(CategoryName, Verbosity, Format, ##__VA_ARGS__); \
            } \
        } \
    } while (false)
